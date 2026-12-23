package org.bof3.port;

import java.io.File;
import java.io.IOException;

final class NativeDisc {
    static {
        System.loadLibrary("SDL3");
        System.loadLibrary("bof3-classic");
    }

    interface Progress {
        void onProgress(int trackIndex, int trackCount, String trackName,
                        long bytesDone, long totalBytes);
        boolean isCancelled();
    }

    static final class Status {
        final boolean installed, redumpExact;
        final int presentTracks, totalTracks, saveCount, modCount;
        final long installedBytes, expectedBytes;
        final String formatLabel, primaryName, summary;

        Status(boolean installed, boolean redumpExact, int presentTracks, int totalTracks,
               int saveCount, int modCount, long installedBytes, long expectedBytes,
               String formatLabel, String primaryName, String summary) {
            this.installed = installed;
            this.redumpExact = redumpExact;
            this.presentTracks = presentTracks;
            this.totalTracks = totalTracks;
            this.saveCount = saveCount;
            this.modCount = modCount;
            this.installedBytes = installedBytes;
            this.expectedBytes = expectedBytes;
            this.formatLabel = formatLabel;
            this.primaryName = primaryName;
            this.summary = summary;
        }
    }

    static Status inspect(File filesDir) throws IOException {
        return nativeInspect(filesDir.getAbsolutePath());
    }
    static Status verify(File filesDir, Progress progress) throws IOException {
        return nativeVerify(filesDir.getAbsolutePath(), progress);
    }
    static String primaryPath(File filesDir) {
        return nativePrimaryPath(filesDir.getAbsolutePath());
    }
    static Status importFds(File filesDir, String[] names, String[] parentIds,
                            int[] depths, int[] fds, Progress progress) throws IOException {
        return nativeImportFds(filesDir.getAbsolutePath(), names, parentIds, depths, fds, progress);
    }
    static void clear(File filesDir) throws IOException {
        nativeClear(filesDir.getAbsolutePath());
    }
    static String sanitizeRenderer(String raw) { return nativeSanitizeRenderer(raw); }
    static String defaultRenderer(boolean hasVulkan) { return nativeDefaultRenderer(hasVulkan); }

    static String formatMb(long bytes) {
        return bytes < 1024L * 1024L
            ? Math.max(0L, bytes) + " B"
            : Math.round(bytes / (1024.0 * 1024.0)) + " MB";
    }

    private static native Status nativeInspect(String filesDir) throws IOException;
    private static native Status nativeVerify(String filesDir, Progress progress) throws IOException;
    private static native String nativePrimaryPath(String filesDir);
    private static native Status nativeImportFds(String filesDir, String[] names, String[] parentIds,
                                                 int[] depths, int[] fds, Progress progress) throws IOException;
    private static native void nativeClear(String filesDir) throws IOException;
    private static native String nativeSanitizeRenderer(String raw);
    private static native String nativeDefaultRenderer(boolean hasVulkan);
}
