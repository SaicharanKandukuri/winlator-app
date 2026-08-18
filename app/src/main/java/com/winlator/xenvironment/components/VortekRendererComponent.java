package com.winlator.xenvironment.components;

import android.content.Context;
import android.util.LongSparseArray;

import androidx.annotation.Keep;

import com.winlator.contentdialog.VortekConfigDialog;
import com.winlator.core.GPUHelper;
import com.winlator.core.GeneralComponents;
import com.winlator.core.KeyValueSet;
import com.winlator.renderer.GPUImage;
import com.winlator.renderer.Texture;
import com.winlator.xconnector.ConnectedClient;
import com.winlator.xconnector.ConnectionHandler;
import com.winlator.xconnector.RequestHandler;
import com.winlator.xconnector.UnixSocketConfig;
import com.winlator.xconnector.XConnectorEpoll;
import com.winlator.xconnector.XInputStream;
import com.winlator.xenvironment.EnvironmentComponent;
import com.winlator.xserver.Drawable;
import com.winlator.xserver.Window;
import com.winlator.xserver.XServer;

import java.io.IOException;
import java.util.Collections;
import java.util.IdentityHashMap;
import java.util.Set;

public class VortekRendererComponent extends EnvironmentComponent implements ConnectionHandler, RequestHandler {
    private static final byte REQUEST_CODE_CREATE_CONTEXT = 1;
    private static final byte REQUEST_CODE_SEND_EXTRA_DATA = 2;
    public static final short IMAGE_CACHE_SIZE = 256;
    public static final int VK_MAX_VERSION = GPUHelper.vkMakeVersion(1, 3, 128);
    private final XServer xServer;
    private final UnixSocketConfig socketConfig;
    private XConnectorEpoll connector;
    private final Options options;
    private final LongSparseArray<GPUImage> managedWindowBuffers = new LongSparseArray<>();
    private final Set<GPUImage> retiredWindowBuffers = Collections.newSetFromMap(new IdentityHashMap<>());

    static {
        System.loadLibrary("vortekrenderer");
    }

    public static class Options {
        public int vkMaxVersion = VK_MAX_VERSION;
        public short maxDeviceMemory = 0;
        public short imageCacheSize = IMAGE_CACHE_SIZE;
        public byte resourceMemoryType = 0;
        public String[] exposedDeviceExtensions = null;
        public String libvulkanPath = null;
        public boolean managedSwapchain = false;
        public boolean forceRobustBufferAccess = true;

        public static Options fromKeyValueSet(Context context, KeyValueSet config) {
            if (config == null || config.isEmpty()) return new Options();

            Options options = new Options();
            String exposedDeviceExtensions = config.get("exposedDeviceExtensions", "all");
            if (!exposedDeviceExtensions.isEmpty() && !exposedDeviceExtensions.equals("all")) {
                options.exposedDeviceExtensions = exposedDeviceExtensions.split("\\|");
            }

            String vkMaxVersion = config.get("vkMaxVersion", VortekConfigDialog.DEFAULT_VK_MAX_VERSION);
            if (!vkMaxVersion.equals(VortekConfigDialog.DEFAULT_VK_MAX_VERSION)) {
                String[] parts = vkMaxVersion.split("\\.");
                options.vkMaxVersion = GPUHelper.vkMakeVersion(Integer.parseInt(parts[0]), Integer.parseInt(parts[1]), 128);
            }

            options.maxDeviceMemory = (short)config.getInt("maxDeviceMemory");
            options.imageCacheSize = (short)config.getInt("imageCacheSize", VortekRendererComponent.IMAGE_CACHE_SIZE);
            options.resourceMemoryType = (byte)config.getInt("resourceMemoryType");
            options.forceRobustBufferAccess = config.getBoolean("forceRobustBufferAccess", true);

            String adrenotoolsDriver = config.get("adrenotoolsDriver");
            options.libvulkanPath = GeneralComponents.getDefinitivePath(GeneralComponents.Type.ADRENOTOOLS_DRIVER, context, adrenotoolsDriver);
            return options;
        }
    }

    public VortekRendererComponent(XServer xServer, UnixSocketConfig socketConfig, Options options) {
        this.xServer = xServer;
        this.socketConfig = socketConfig;
        this.options = options;

        String nativeLibraryDir = xServer.activity.getApplicationInfo().nativeLibraryDir;
        initVulkanWrapper(nativeLibraryDir, options.libvulkanPath);
    }

    @Override
    public void start() {
        if (connector != null) return;
        connector = new XConnectorEpoll(socketConfig, this, this);
        connector.setInitialInputBufferCapacity(8);
        connector.setInitialOutputBufferCapacity(0);
        connector.start();
    }

    @Override
    public void stop() {
        if (connector != null) {
            connector.destroy();
            connector = null;
        }
        releaseManagedWindowBuffers();
    }

    @Keep
    private int getWindowWidth(int windowId) {
        Window window = xServer.windowManager.getWindow(windowId);
        return window != null ? window.getWidth() : 0;
    }

    @Keep
    private int getWindowHeight(int windowId) {
        Window window = xServer.windowManager.getWindow(windowId);
        return window != null ? window.getHeight() : 0;
    }

    @Keep
    private long getWindowHardwareBuffer(int windowId, boolean useHALPixelFormatBGRA8888) {
        Window window = xServer.windowManager.getWindow(windowId);
        if (window != null) {
            Drawable drawable = window.getContent();
            final Texture texture = drawable.getTexture();

            if (!(texture instanceof GPUImage)) {
                xServer.getRenderer().xServerView.queueEvent(texture::destroy);
                drawable.setTexture(new GPUImage(drawable, false, useHALPixelFormatBGRA8888));
            }

            return ((GPUImage)drawable.getTexture()).getHardwareBufferPtr();
        }

        return 0;
    }

    @Keep
    private long createWindowHardwareBuffer(int windowId, boolean useHALPixelFormatBGRA8888) {
        Window window = xServer.windowManager.getWindow(windowId);
        if (window == null) return 0;

        GPUImage image = new GPUImage(window.getContent(), false, useHALPixelFormatBGRA8888);
        long hardwareBufferPtr = image.getHardwareBufferPtr();
        if (hardwareBufferPtr == 0) {
            queueDestroy(image);
            return 0;
        }

        synchronized (managedWindowBuffers) {
            managedWindowBuffers.put(hardwareBufferPtr, image);
        }
        return hardwareBufferPtr;
    }

    @Keep
    private void destroyWindowHardwareBuffer(long hardwareBufferPtr) {
        GPUImage image;
        boolean displayed = false;
        synchronized (managedWindowBuffers) {
            image = managedWindowBuffers.get(hardwareBufferPtr);
            if (image == null) return;
            managedWindowBuffers.remove(hardwareBufferPtr);

            Drawable drawable = image.getOwner();
            if (drawable != null) {
                synchronized (drawable.renderLock) {
                    displayed = drawable.getTexture() == image;
                }
            }
            if (displayed) retiredWindowBuffers.add(image);
        }

        if (!displayed) queueDestroy(image);
    }

    @Keep
    private void presentWindowHardwareBuffer(int windowId, long hardwareBufferPtr, int acquireFenceFd) {
        Texture previous;
        boolean destroyPrevious = false;

        synchronized (managedWindowBuffers) {
            GPUImage image = managedWindowBuffers.get(hardwareBufferPtr);
            Window window = xServer.windowManager.getWindow(windowId);
            if (image == null || window == null) {
                if (acquireFenceFd >= 0) GPUImage.closeAcquireFence(acquireFenceFd);
                return;
            }

            Drawable drawable = window.getContent();
            synchronized (drawable.renderLock) {
                previous = drawable.getTexture();
                image.setAcquireFenceFd(acquireFenceFd);
                drawable.setTexture(image);
                drawable.forceUpdate();
            }

            if (previous != null && previous != image) {
                if (previous instanceof GPUImage) {
                    GPUImage previousImage = (GPUImage)previous;
                    destroyPrevious = retiredWindowBuffers.remove(previousImage) ||
                                      managedWindowBuffers.indexOfValue(previousImage) < 0;
                }
                else destroyPrevious = true;
            }
        }

        if (destroyPrevious) queueDestroy(previous);
    }

    private void releaseManagedWindowBuffers() {
        synchronized (managedWindowBuffers) {
            for (int i = 0; i < managedWindowBuffers.size(); i++) {
                GPUImage image = managedWindowBuffers.valueAt(i);
                if (!isDisplayed(image)) queueDestroy(image);
            }
            for (GPUImage image : retiredWindowBuffers) {
                if (!isDisplayed(image)) queueDestroy(image);
            }
            managedWindowBuffers.clear();
            retiredWindowBuffers.clear();
        }
    }

    private void queueDestroy(Texture texture) {
        xServer.getRenderer().xServerView.queueEvent(texture::destroy);
    }

    private boolean isDisplayed(GPUImage image) {
        Drawable drawable = image.getOwner();
        if (drawable == null) return false;
        synchronized (drawable.renderLock) {
            return drawable.getTexture() == image;
        }
    }

    @Keep
    private void updateWindowContent(int windowId) {
        Window window = xServer.windowManager.getWindow(windowId);
        if (window != null) {
            Drawable drawable = window.getContent();
            synchronized (drawable.renderLock) {
                drawable.forceUpdate();
            }
        }
    }

    @Override
    public void handleConnectionShutdown(ConnectedClient client) {
        if (client.getTag() != null) {
            long contextPtr = (long)client.getTag();
            destroyVkContext(contextPtr);
        }
    }

    @Override
    public void handleNewConnection(ConnectedClient client) {}

    @Override
    public boolean handleRequest(ConnectedClient client) throws IOException {
        XInputStream inputStream = client.getInputStream();
        if (inputStream.available() < 8) return false;
        int requestCode = inputStream.readInt();
        int requestLength = inputStream.readInt();

        if (requestCode == REQUEST_CODE_CREATE_CONTEXT) {
            long contextPtr = createVkContext(client.fd, options);
            if (contextPtr > 0) {
                client.setTag(contextPtr);
            }
            else connector.killConnection(client);
        }
        else if (requestCode > Short.MAX_VALUE && (requestCode >> 16) == REQUEST_CODE_SEND_EXTRA_DATA) {
            int requestId = requestCode & 0xffff;
            long contextPtr = (long)client.getTag();
            boolean success = handleExtraDataRequest(contextPtr, requestId, requestLength);
            if (!success) throw new IOException("Failed to handle extra data request.");
        }

        return true;
    }

    private native long createVkContext(int clientFd, Options options);

    private native void destroyVkContext(long contextPtr);

    private native void initVulkanWrapper(String nativeLibraryDir, String libvulkanPath);

    private native boolean handleExtraDataRequest(long contextPtr, int requestCode, int requestLength);
}
