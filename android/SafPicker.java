package org.bof3.port;

import android.content.ClipData;
import android.content.ContentResolver;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import android.provider.OpenableColumns;

import java.io.File;
import java.io.IOException;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

/** Walks Android SAF trees/selections and hands detached read-only fds to native code. */
final class SafPicker {
    private static final int MAX_DEPTH = 3;
    private static final String[] TREE_COLS = {
        Document.COLUMN_DISPLAY_NAME, Document.COLUMN_DOCUMENT_ID, Document.COLUMN_MIME_TYPE};

    private static final class Entry {
        final String name, parentId;
        final int depth;
        final Uri uri;
        Entry(String name, String parentId, int depth, Uri uri) {
            this.name = name; this.parentId = parentId; this.depth = depth; this.uri = uri;
        }
    }

    static NativeDisc.Status importTree(File filesDir, ContentResolver resolver, Uri tree,
                                        NativeDisc.Progress progress) throws IOException {
        List<Entry> entries = new ArrayList<>();
        Set<String> visited = new HashSet<>();
        ArrayDeque<Object[]> queue = new ArrayDeque<>();
        queue.add(new Object[] {DocumentsContract.getTreeDocumentId(tree), 0});
        while (!queue.isEmpty()) {
            Object[] node = queue.removeFirst();
            String dirId = (String) node[0];
            int depth = (Integer) node[1];
            if (!visited.add(dirId)) continue;
            Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, dirId);
            try (Cursor c = resolver.query(children, TREE_COLS, null, null, null)) {
                if (c == null) {
                    if (depth == 0) throw new IOException("Cannot read the selected folder.");
                    continue;
                }
                while (c.moveToNext()) {
                    String name = c.getString(0), id = c.getString(1), mime = c.getString(2);
                    if (name == null || id == null) continue;
                    if (Document.MIME_TYPE_DIR.equals(mime)) {
                        if (depth < MAX_DEPTH) queue.add(new Object[] {id, depth + 1});
                    } else {
                        entries.add(new Entry(name, dirId, depth,
                            DocumentsContract.buildDocumentUriUsingTree(tree, id)));
                    }
                }
            }
        }
        return openAndImport(filesDir, resolver, entries, progress);
    }

    static NativeDisc.Status importFiles(File filesDir, ContentResolver resolver, List<Uri> uris,
                                         NativeDisc.Progress progress) throws IOException {
        List<Entry> entries = new ArrayList<>();
        for (Uri uri : uris) {
            String name = displayName(resolver, uri);
            if (name != null && !name.isEmpty()) entries.add(new Entry(name, "", 0, uri));
        }
        return openAndImport(filesDir, resolver, entries, progress);
    }

    static List<Uri> extractUris(Intent data) {
        List<Uri> out = new ArrayList<>();
        if (data == null) return out;
        ClipData clip = data.getClipData();
        if (clip != null) {
            for (int i = 0; i < clip.getItemCount(); i++) {
                Uri u = clip.getItemAt(i).getUri();
                if (u != null) out.add(u);
            }
        } else if (data.getData() != null) out.add(data.getData());
        return out;
    }

    private static NativeDisc.Status openAndImport(File filesDir, ContentResolver resolver,
                                                   List<Entry> entries,
                                                   NativeDisc.Progress progress) throws IOException {
        int n = entries.size();
        String[] names = new String[n], parents = new String[n];
        int[] depths = new int[n], fds = new int[n];
        java.util.Arrays.fill(fds, -1);
        try {
            for (int i = 0; i < n; i++) {
                Entry e = entries.get(i);
                ParcelFileDescriptor pfd = resolver.openFileDescriptor(e.uri, "r");
                if (pfd == null) throw new IOException("Cannot open " + e.name);
                names[i] = e.name; parents[i] = e.parentId; depths[i] = e.depth;
                fds[i] = pfd.detachFd();
            }
            return NativeDisc.importFds(filesDir, names, parents, depths, fds, progress);
        } finally {
            for (int fd : fds) {
                if (fd >= 0) {
                    try { ParcelFileDescriptor.adoptFd(fd).close(); } catch (IOException ignored) {}
                }
            }
        }
    }

    private static String displayName(ContentResolver resolver, Uri uri) {
        try (Cursor c = resolver.query(uri, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst() && c.getString(0) != null) return c.getString(0).trim();
        } catch (RuntimeException ignored) {}
        String last = uri.getLastPathSegment();
        if (last == null) return null;
        int sep = Math.max(last.lastIndexOf('/'), last.lastIndexOf(':'));
        return (sep >= 0 ? last.substring(sep + 1) : last).trim();
    }
}
