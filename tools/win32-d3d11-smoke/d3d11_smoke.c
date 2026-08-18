#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *log_path =
    "C:\\users\\xuser\\Desktop\\udroid-d3d11-smoke.log";

static void probe_log(const char *stage) {
    FILE *log = fopen(log_path, "a");
    if (!log) return;
    fprintf(log, "%s\n", stage);
    fclose(log);
}

static const char *feature_level_name(D3D_FEATURE_LEVEL level) {
    switch (level) {
        case D3D_FEATURE_LEVEL_11_1: return "11_1";
        case D3D_FEATURE_LEVEL_11_0: return "11_0";
        case D3D_FEATURE_LEVEL_10_1: return "10_1";
        case D3D_FEATURE_LEVEL_10_0: return "10_0";
        default: return "unknown";
    }
}

static void probe_feature_levels(const char *name,
                                 const D3D_FEATURE_LEVEL *levels,
                                 UINT level_count) {
    ID3D11Device *device = NULL;
    ID3D11DeviceContext *context = NULL;
    D3D_FEATURE_LEVEL selected_level = 0;
    HRESULT result = D3D11CreateDevice(
        NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0,
        levels, level_count, D3D11_SDK_VERSION,
        &device, &selected_level, &context);

    FILE *log = fopen(log_path, "a");
    if (log) {
        if (SUCCEEDED(result)) {
            fprintf(log, "feature-level-probe %s: ok selected=%s\n",
                    name, feature_level_name(selected_level));
        } else {
            fprintf(log, "feature-level-probe %s: failed HRESULT=0x%08lx\n",
                    name, (unsigned long)result);
        }
        fclose(log);
    }

    if (context) ID3D11DeviceContext_Release(context);
    if (device) ID3D11Device_Release(device);
}

static void fail(HWND window, const char *message) {
    probe_log(message);
    MessageBoxA(window, message, "uDroid D3D11 smoke failed",
                MB_OK | MB_ICONERROR);
    ExitProcess(1);
}

static void fail_hresult(HWND window, const char *message, HRESULT result) {
    char detail[192];
    snprintf(detail, sizeof(detail), "%s (HRESULT=0x%08lx)", message,
             (unsigned long)result);
    fail(window, detail);
}

static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam,
                                    LPARAM lparam) {
    if (message == WM_CLOSE || message == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(window, message, wparam, lparam);
}

static double counter_ms(LARGE_INTEGER frequency) {
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    return (double)counter.QuadPart * 1000.0 / (double)frequency.QuadPart;
}

static int compare_doubles(const void *left, const void *right) {
    const double a = *(const double *)left;
    const double b = *(const double *)right;
    return (a > b) - (a < b);
}

static double percentile(double *values, uint32_t count, double quantile) {
    qsort(values, count, sizeof(*values), compare_doubles);
    uint32_t index = (uint32_t)((count - 1) * quantile + 0.5);
    return values[index];
}

typedef struct Vertex {
    float position[2];
    float color[3];
} Vertex;

int WINAPI WinMain(HINSTANCE application, HINSTANCE previous, LPSTR command_line,
                   int show_command) {
    (void)previous;
    (void)command_line;
    (void)show_command;
    remove(log_path);
    probe_log("start");

    const char *class_name = "uDroidD3D11Smoke";
    WNDCLASSA window_class = {
        .style = CS_HREDRAW | CS_VREDRAW,
        .lpfnWndProc = window_proc,
        .hInstance = application,
        .hCursor = LoadCursorA(NULL, IDC_ARROW),
        .lpszClassName = class_name,
    };
    if (!RegisterClassA(&window_class)) return 1;

    HWND window = CreateWindowExA(0, class_name, "uDroid D3D11 via DXVK",
                                  WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                  CW_USEDEFAULT, CW_USEDEFAULT, 800, 480,
                                  NULL, NULL, application, NULL);
    if (!window) return 1;

    HMODULE compiler_module = NULL;
    const char *compiler_names[] = {
        "d3dcompiler_47.dll",
        "d3dcompiler_46.dll",
        "d3dcompiler_43.dll",
    };
    for (uint32_t i = 0; i < 3 && !compiler_module; i++)
        compiler_module = LoadLibraryA(compiler_names[i]);
    if (!compiler_module) fail(window, "No D3DCompiler DLL was found");
    pD3DCompile compile_shader =
        (pD3DCompile)GetProcAddress(compiler_module, "D3DCompile");
    if (!compile_shader) fail(window, "D3DCompile entry point was not found");

    const D3D_FEATURE_LEVEL level_11_1_only[] = {
        D3D_FEATURE_LEVEL_11_1,
    };
    const D3D_FEATURE_LEVEL level_11_1_fallback[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_0,
    };
    const D3D_FEATURE_LEVEL level_11_0_only[] = {
        D3D_FEATURE_LEVEL_11_0,
    };
    probe_feature_levels("11_1-only", level_11_1_only, 1);
    probe_feature_levels("11_1-then-11_0", level_11_1_fallback, 3);
    probe_feature_levels("11_0-only", level_11_0_only, 1);

    DXGI_SWAP_CHAIN_DESC swapchain_desc = {0};
    swapchain_desc.BufferDesc.Width = 800;
    swapchain_desc.BufferDesc.Height = 480;
    swapchain_desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    swapchain_desc.SampleDesc.Count = 1;
    swapchain_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swapchain_desc.BufferCount = 2;
    swapchain_desc.OutputWindow = window;
    swapchain_desc.Windowed = TRUE;
    swapchain_desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    const D3D_FEATURE_LEVEL requested_levels[] = {
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_0,
    };
    D3D_FEATURE_LEVEL selected_level = 0;
    IDXGISwapChain *swapchain = NULL;
    ID3D11Device *device = NULL;
    ID3D11DeviceContext *context = NULL;
    HRESULT result = D3D11CreateDeviceAndSwapChain(
        NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0,
        requested_levels, 2, D3D11_SDK_VERSION, &swapchain_desc,
        &swapchain, &device, &selected_level, &context);
    if (FAILED(result))
        fail_hresult(window, "D3D11CreateDeviceAndSwapChain failed", result);
    probe_log("device-and-swapchain-created");

    ID3D11Texture2D *back_buffer = NULL;
    result = IDXGISwapChain_GetBuffer(swapchain, 0, &IID_ID3D11Texture2D,
                                      (void **)&back_buffer);
    if (FAILED(result)) fail(window, "IDXGISwapChain::GetBuffer failed");

    ID3D11RenderTargetView *render_target = NULL;
    result = ID3D11Device_CreateRenderTargetView(device,
                                                 (ID3D11Resource *)back_buffer,
                                                 NULL, &render_target);
    ID3D11Texture2D_Release(back_buffer);
    if (FAILED(result)) fail(window, "CreateRenderTargetView failed");
    probe_log("render-target-created");

    static const char shader_source[] =
        "struct VSIn { float2 position : POSITION; float3 color : COLOR; };"
        "struct VSOut { float4 position : SV_POSITION; float3 color : COLOR; };"
        "VSOut vs_main(VSIn input) {"
        "  VSOut output;"
        "  output.position = float4(input.position, 0.0, 1.0);"
        "  output.color = input.color;"
        "  return output;"
        "}"
        "float4 ps_main(VSOut input) : SV_TARGET {"
        "  return float4(input.color, 1.0);"
        "}";
    ID3DBlob *vertex_bytecode = NULL;
    ID3DBlob *pixel_bytecode = NULL;
    ID3DBlob *shader_error = NULL;
    result = compile_shader(shader_source, strlen(shader_source), NULL, NULL, NULL,
                            "vs_main", "vs_4_0", 0, 0,
                            &vertex_bytecode, &shader_error);
    if (FAILED(result)) fail(window, "D3DCompile vertex shader failed");
    if (shader_error) {
        ID3D10Blob_Release(shader_error);
        shader_error = NULL;
    }
    result = compile_shader(shader_source, strlen(shader_source), NULL, NULL, NULL,
                            "ps_main", "ps_4_0", 0, 0,
                            &pixel_bytecode, &shader_error);
    if (FAILED(result)) fail(window, "D3DCompile pixel shader failed");
    if (shader_error) ID3D10Blob_Release(shader_error);

    ID3D11VertexShader *vertex_shader = NULL;
    ID3D11PixelShader *pixel_shader = NULL;
    result = ID3D11Device_CreateVertexShader(
        device, ID3D10Blob_GetBufferPointer(vertex_bytecode),
        ID3D10Blob_GetBufferSize(vertex_bytecode), NULL, &vertex_shader);
    if (FAILED(result)) fail(window, "CreateVertexShader failed");
    result = ID3D11Device_CreatePixelShader(
        device, ID3D10Blob_GetBufferPointer(pixel_bytecode),
        ID3D10Blob_GetBufferSize(pixel_bytecode), NULL, &pixel_shader);
    if (FAILED(result)) fail(window, "CreatePixelShader failed");

    const D3D11_INPUT_ELEMENT_DESC input_elements[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0,
          D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "COLOR", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 8,
          D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };
    ID3D11InputLayout *input_layout = NULL;
    result = ID3D11Device_CreateInputLayout(
        device, input_elements, 2,
        ID3D10Blob_GetBufferPointer(vertex_bytecode),
        ID3D10Blob_GetBufferSize(vertex_bytecode), &input_layout);
    ID3D10Blob_Release(pixel_bytecode);
    ID3D10Blob_Release(vertex_bytecode);
    if (FAILED(result)) fail(window, "CreateInputLayout failed");

    static const Vertex vertices[] = {
        { {  0.00f,  0.72f }, { 0.10f, 0.85f, 0.95f } },
        { {  0.72f, -0.62f }, { 0.88f, 0.20f, 0.62f } },
        { { -0.72f, -0.62f }, { 0.30f, 0.92f, 0.38f } },
    };
    D3D11_BUFFER_DESC vertex_buffer_desc = {
        .ByteWidth = sizeof(vertices),
        .Usage = D3D11_USAGE_DEFAULT,
        .BindFlags = D3D11_BIND_VERTEX_BUFFER,
    };
    D3D11_SUBRESOURCE_DATA vertex_data = {
        .pSysMem = vertices,
    };
    ID3D11Buffer *vertex_buffer = NULL;
    result = ID3D11Device_CreateBuffer(device, &vertex_buffer_desc,
                                       &vertex_data, &vertex_buffer);
    if (FAILED(result)) fail(window, "CreateBuffer failed");

    D3D11_VIEWPORT viewport = {
        .Width = 800.0f,
        .Height = 480.0f,
        .MinDepth = 0.0f,
        .MaxDepth = 1.0f,
    };
    ID3D11DeviceContext_OMSetRenderTargets(context, 1, &render_target, NULL);
    ID3D11DeviceContext_RSSetViewports(context, 1, &viewport);
    ID3D11DeviceContext_IASetInputLayout(context, input_layout);
    UINT vertex_stride = sizeof(Vertex);
    UINT vertex_offset = 0;
    ID3D11DeviceContext_IASetVertexBuffers(context, 0, 1, &vertex_buffer,
                                           &vertex_stride, &vertex_offset);
    ID3D11DeviceContext_IASetPrimitiveTopology(
        context, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(context, vertex_shader, NULL, 0);
    ID3D11DeviceContext_PSSetShader(context, pixel_shader, NULL, 0);
    probe_log("shader-pipeline-created");

    const float warmup_color[4] = { 0.025f, 0.055f, 0.095f, 1.0f };
    ID3D11DeviceContext_ClearRenderTargetView(context, render_target, warmup_color);
    ID3D11DeviceContext_Draw(context, 3, 0);
    result = IDXGISwapChain_Present(swapchain, 0, 0);
    if (FAILED(result)) fail(window, "Warm-up Present failed");
    probe_log("warmup-triangle-presented");
    Sleep(2500);

    enum { FRAME_COUNT = 360 };
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    double present_times[FRAME_COUNT];
    double start = counter_ms(frequency);
    uint32_t completed_frames = 0;

    for (uint32_t frame = 0; frame < FRAME_COUNT; frame++) {
        MSG message;
        while (PeekMessageA(&message, NULL, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) goto finished;
            TranslateMessage(&message);
            DispatchMessageA(&message);
        }

        float phase = (float)(frame % 120) / 119.0f;
        const float color[4] = {
            0.04f + 0.20f * phase,
            0.10f + 0.30f * (1.0f - phase),
            0.46f - 0.20f * phase,
            1.0f,
        };
        ID3D11DeviceContext_ClearRenderTargetView(context, render_target, color);
        ID3D11DeviceContext_Draw(context, 3, 0);

        double present_start = counter_ms(frequency);
        result = IDXGISwapChain_Present(swapchain, 1, 0);
        present_times[frame] = counter_ms(frequency) - present_start;
        if (FAILED(result)) fail(window, "IDXGISwapChain::Present failed");
        completed_frames++;
        if (frame == 0) probe_log("first-frame-presented");

        char title[160];
        snprintf(title, sizeof(title),
                 "uDroid D3D11 via DXVK - feature level %x - frame %u/%u",
                 (unsigned int)selected_level, frame + 1, FRAME_COUNT);
        SetWindowTextA(window, title);
    }

finished:
    {
        double elapsed_ms = counter_ms(frequency) - start;
        char message[512];
        snprintf(message, sizeof(message),
                 "%u D3D11 frames completed through DXVK.\n\n"
                 "Rate: %.1f frames/s\n"
                 "Present: p50 %.3f ms, p95 %.3f ms\n"
                 "Feature level: 0x%x\n"
                 "Back buffer: R8G8B8A8_UNORM\n"
                 "Pipeline: compiled HLSL vertex + pixel shaders",
                 completed_frames,
                 completed_frames ? completed_frames * 1000.0 / elapsed_ms : 0.0,
                 completed_frames ? percentile(present_times, completed_frames, 0.50) : 0.0,
                 completed_frames ? percentile(present_times, completed_frames, 0.95) : 0.0,
                 (unsigned int)selected_level);
        MessageBoxA(window, message, "uDroid D3D11/DXVK smoke passed",
                    MB_OK | MB_ICONINFORMATION);
    }

    ID3D11DeviceContext_ClearState(context);
    ID3D11DeviceContext_Flush(context);
    ID3D11Buffer_Release(vertex_buffer);
    ID3D11InputLayout_Release(input_layout);
    ID3D11PixelShader_Release(pixel_shader);
    ID3D11VertexShader_Release(vertex_shader);
    ID3D11RenderTargetView_Release(render_target);
    ID3D11DeviceContext_Release(context);
    ID3D11Device_Release(device);
    IDXGISwapChain_Release(swapchain);
    FreeLibrary(compiler_module);
    return 0;
}
