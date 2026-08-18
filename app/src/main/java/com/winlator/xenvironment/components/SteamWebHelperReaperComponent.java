package com.winlator.xenvironment.components;

import android.os.Process;
import android.util.Log;

import com.winlator.core.ProcessHelper;
import com.winlator.xenvironment.EnvironmentComponent;
import com.winlator.xenvironment.RootFS;

import java.io.File;
import java.io.IOException;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;

/**
 * Keeps Steam's Chromium UI out of memory during non-Steam shortcut sessions.
 *
 * The executable is renamed, never deleted. Normal Steam sessions leave CEF enabled, and every
 * session repairs a stale rename before Wine starts so an Android process kill cannot strand Steam.
 */
public class SteamWebHelperReaperComponent extends EnvironmentComponent {
    private static final String TAG = "SteamWebHelperReaper";
    private static final String WEB_HELPER = "steamwebhelper.exe";
    private static final String BLOCKED_SUFFIX = ".winlator-blocked";
    private static final long POLL_INTERVAL_MS = 250L;
    private static final long STEAM_BOOTSTRAP_GRACE_MS = 90_000L;
    private static final Object FILE_LOCK = new Object();

    private static final Set<String> NON_GAME_PROCESSES = new HashSet<>();

    static {
        String[] names = {
            "cmd.exe", "conhost.exe", "control.exe", "cscript.exe", "explorer.exe",
            "msiexec.exe", "plugplay.exe", "reg.exe", "regedit.exe", "rpcss.exe",
            "rundll32.exe", "services.exe", "start.exe", "steam.exe",
            "steamerrorreporter.exe", "steamerrorreporter64.exe", "steamservice.exe",
            "steamsysinfo.exe", "steamxboxutil.exe", "steamxboxutil64.exe", WEB_HELPER,
            "gameoverlayui.exe", "svchost.exe", "taskkill.exe", "wfm.exe", "wineboot.exe",
            "winebrowser.exe", "winedevice.exe", "winemenubuilder.exe", "winhandler.exe",
            "wscript.exe"
        };
        for (String name : names) NON_GAME_PROCESSES.add(name);
    }

    private final boolean enabled;
    private volatile boolean running;
    private Thread monitorThread;

    public SteamWebHelperReaperComponent(boolean enabled) {
        this.enabled = enabled;
    }

    @Override
    public void start() {
        if (!enabled || running) return;

        running = true;
        monitorThread = new Thread(this::reapWebHelpers, "SteamWebHelperReaper");
        monitorThread.setDaemon(true);
        monitorThread.start();
    }

    @Override
    public void stop() {
        running = false;
        Thread thread = monitorThread;
        monitorThread = null;
        if (thread != null) {
            thread.interrupt();
            if (thread != Thread.currentThread()) {
                try {
                    thread.join(1000L);
                }
                catch (InterruptedException e) {
                    Thread.currentThread().interrupt();
                }
            }
        }
        restoreStaleBlocks(environment.getRootFS());
    }

    private void reapWebHelpers() {
        long firstWebHelperSeenAt = 0L;
        boolean helperBlocked = false;

        while (running) {
            List<ProcessHelper.PStat> processes = ProcessHelper.getChildProcesses();
            if (helperBlocked) {
                killWebHelperProcesses(processes);
            }
            else {
                ProcessHelper.PStat gameProcess = findGameProcess(processes);
                boolean webHelperRunning = hasWebHelperProcess(processes);
                if (webHelperRunning && firstWebHelperSeenAt == 0L) {
                    firstWebHelperSeenAt = android.os.SystemClock.elapsedRealtime();
                }

                boolean bootstrapExpired = firstWebHelperSeenAt != 0L &&
                    android.os.SystemClock.elapsedRealtime() - firstWebHelperSeenAt >= STEAM_BOOTSTRAP_GRACE_MS;
                if (gameProcess != null || bootstrapExpired) {
                    helperBlocked = blockWebHelperExecutables(environment.getRootFS());
                    killWebHelperProcesses(processes);
                    String reason = gameProcess != null ? "game process "+gameProcess.name :
                        "Steam bootstrap limit";
                    Log.i(TAG, reason+" reached; Steam CEF blocked");
                }
            }

            try {
                Thread.sleep(POLL_INTERVAL_MS);
            }
            catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                break;
            }
        }
    }

    private static ProcessHelper.PStat findGameProcess(List<ProcessHelper.PStat> processes) {
        for (ProcessHelper.PStat process : processes) {
            if (!process.guestProcess || process.state == ProcessHelper.PState.ZOMBIE ||
                process.state == ProcessHelper.PState.DEAD) continue;
            if (isGameProcessName(process.name)) return process;
        }
        return null;
    }

    private static boolean isGameProcessName(String processName) {
        if (processName == null) return false;
        String name = processName.toLowerCase(Locale.ENGLISH);
        if (!name.endsWith(".exe") || NON_GAME_PROCESSES.contains(name)) return false;
        return !name.contains("crashhandler") && !name.contains("crashreporter") &&
               !name.contains("unins") && !name.contains("updater");
    }

    private static boolean hasWebHelperProcess(List<ProcessHelper.PStat> processes) {
        for (ProcessHelper.PStat process : processes) {
            if (WEB_HELPER.equalsIgnoreCase(process.name) && process.state != ProcessHelper.PState.DEAD) {
                return true;
            }
        }
        return false;
    }

    private static void killWebHelperProcesses(List<ProcessHelper.PStat> processes) {
        for (ProcessHelper.PStat process : processes) {
            if (WEB_HELPER.equalsIgnoreCase(process.name) && process.state != ProcessHelper.PState.DEAD) {
                Process.killProcess(process.pid);
            }
        }
    }

    public static void prepareSession(RootFS rootFS) {
        synchronized (FILE_LOCK) {
            restoreStaleBlocksLocked(rootFS);
        }
    }

    private static boolean blockWebHelperExecutables(RootFS rootFS) {
        synchronized (FILE_LOCK) {
            return blockWebHelperExecutablesLocked(rootFS);
        }
    }

    private static boolean blockWebHelperExecutablesLocked(RootFS rootFS) {
        boolean blocked = false;
        for (File executable : getWebHelperExecutables(rootFS)) {
            File backup = new File(executable.getPath()+BLOCKED_SUFFIX);
            if (backup.isFile() || (executable.isFile() && executable.renameTo(backup))) {
                blocked = true;
            }
        }
        return blocked;
    }

    public static void restoreStaleBlocks(RootFS rootFS) {
        synchronized (FILE_LOCK) {
            restoreStaleBlocksLocked(rootFS);
        }
    }

    private static void restoreStaleBlocksLocked(RootFS rootFS) {
        for (File executable : getWebHelperExecutables(rootFS)) {
            File backup = new File(executable.getPath()+BLOCKED_SUFFIX);
            if (!backup.isFile()) continue;

            if (executable.isFile()) {
                // Steam may have repaired CEF while it was blocked. Prefer its new copy.
                if (!backup.delete()) Log.w(TAG, "Could not remove stale CEF backup: "+backup);
            }
            else if (!backup.renameTo(executable)) {
                Log.w(TAG, "Could not restore Steam CEF executable: "+executable);
            }
        }
    }

    private static Set<File> getWebHelperExecutables(RootFS rootFS) {
        Set<File> result = new HashSet<>();
        File driveC = new File(rootFS.getRootDir(), RootFS.WINEPREFIX+"/drive_c");
        String[] steamRoots = {"Program Files (x86)/Steam", "Program Files/Steam", "Steam"};
        String[] cefVariants = {"cef.win7x64", "cef.win7"};

        for (String steamRoot : steamRoots) {
            for (String cefVariant : cefVariants) {
                File candidate = new File(driveC,
                    steamRoot+"/bin/cef/"+cefVariant+"/"+WEB_HELPER);
                try {
                    result.add(candidate.getCanonicalFile());
                }
                catch (IOException e) {
                    result.add(candidate.getAbsoluteFile());
                }
            }
        }
        return result;
    }
}
