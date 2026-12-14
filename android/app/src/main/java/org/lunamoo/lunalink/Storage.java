package org.lunamoo.lunalink;

import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.HashMap;
import java.util.Map;

/**
 * A copy of everything LunaLink keeps (settings, health data, faces and their previews) in a folder the user picks.
 * The app's own storage disappears when it is uninstalled; that folder does not, and picking it again after a
 * reinstall brings the data back. Plain mirror: newer files win, the app's copy stays the working one.
 */
final class Storage {
    private Storage() {}

    static final int REQ_FOLDER = 4105;
    private static final String PREFS = "storage", KEY = "tree";
    private static final Object lock = new Object();
    private static volatile boolean dirty, running;

    static native void nativeOnRestored(int files);

    private static Context ctx() {
        LunaLinkActivity a = LunaLinkActivity.instance();
        return a == null ? null : a.getApplicationContext();
    }

    private static Uri tree(Context c) {
        String s = c.getSharedPreferences(PREFS, 0).getString(KEY, null);
        if (s == null) return null;
        Uri u = Uri.parse(s);
        for (android.content.UriPermission p : c.getContentResolver().getPersistedUriPermissions())
            if (p.getUri().equals(u) && p.isWritePermission()) return u;
        return null;  // permission gone
    }

    /** Called from native code: the folder's name, or "" when none is set. */
    static String folder() {
        Context c = ctx();
        Uri u = c == null ? null : tree(c);
        if (u == null) return "";
        String id = DocumentsContract.getTreeDocumentId(u);
        int colon = id.indexOf(':');
        return colon >= 0 ? id.substring(colon + 1) : id;
    }

    /** Called from native code: the system folder picker. */
    static void pick() {
        LunaLinkActivity a = LunaLinkActivity.instance();
        if (a == null) return;
        a.runOnUiThread(() -> {
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
            i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
                | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
            try {
                a.startActivityForResult(i, REQ_FOLDER);
            } catch (Throwable t) {
                Ble.nativeOnLog("no folder picker: " + t);
            }
        });
    }

    static void onPicked(Context c, Uri u) {
        c.getContentResolver().takePersistableUriPermission(u,
            Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
        c.getSharedPreferences(PREFS, 0).edit().putString(KEY, u.toString()).apply();
        new Thread(() -> {
            int n = 0;
            try {
                synchronized (lock) {
                    n = restore(c, u);  // a copy from before (another install) comes back first
                    mirror(c, u);
                }
            } catch (Throwable t) {
                Ble.nativeOnLog("data folder: " + t);
            }
            if (LunaLinkActivity.nativeReady) nativeOnRestored(n);
        }, "storage").start();
    }

    /** Called from native code after LunaLink changed its files: copies them out (a few seconds later, once). */
    static void sync() {
        dirty = true;
        if (running) return;
        running = true;
        new Thread(() -> {
            try {
                while (dirty) {
                    dirty = false;
                    Thread.sleep(2000);  // let a burst of changes settle
                    Context c = ctx();
                    Uri u = c == null ? null : tree(c);
                    if (u == null) break;
                    synchronized (lock) {
                        mirror(c, u);
                    }
                }
            } catch (Throwable t) {
                Ble.nativeOnLog("data folder: " + t);
            } finally {
                running = false;
            }
        }, "storage").start();
    }

    /** Called from native code: copies in what was added to one subfolder of the data folder (e.g. "apps"). */
    static void rescan(String sub) {
        new Thread(() -> {
            int n = 0;
            try {
                Context c = ctx();
                Uri u = c == null ? null : tree(c);
                if (u != null) {
                    synchronized (lock) {
                        ContentResolver cr = c.getContentResolver();
                        String root = find(cr, u, DocumentsContract.getTreeDocumentId(u), "LunaLink", false);
                        String dir = root == null ? null : find(cr, u, root, sub, false);
                        if (dir != null) n = restoreDir(cr, u, dir, new File(c.getFilesDir(), sub), false);
                    }
                }
            } catch (Throwable t) {
                Ble.nativeOnLog("data folder: " + t);
            }
            nativeOnRescanned(n);
        }, "storage").start();
    }

    static native void nativeOnRescanned(int files);

    /** Called from native code when LunaLink deletes one of its files (path relative to its data folder). */
    static void remove(String rel) {
        new Thread(() -> {
            Context c = ctx();
            Uri u = c == null ? null : tree(c);
            if (u == null) return;
            synchronized (lock) {
                try {
                    String id = find(c.getContentResolver(), u, DocumentsContract.getTreeDocumentId(u), rel, false);
                    if (id != null) DocumentsContract.deleteDocument(c.getContentResolver(),
                        DocumentsContract.buildDocumentUriUsingTree(u, id));
                } catch (Throwable t) {
                    Ble.nativeOnLog("data folder: " + t);
                }
            }
        }, "storage").start();
    }

    // ------------------------------------------------------------------ folder walking

    private static final class Entry {
        String id;
        boolean dir;
        long size, modified;
    }

    private static Map<String, Entry> children(ContentResolver cr, Uri tree, String parentId) {
        Map<String, Entry> out = new HashMap<>();
        Uri q = DocumentsContract.buildChildDocumentsUriUsingTree(tree, parentId);
        String[] cols = {DocumentsContract.Document.COLUMN_DOCUMENT_ID, DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                         DocumentsContract.Document.COLUMN_MIME_TYPE, DocumentsContract.Document.COLUMN_SIZE,
                         DocumentsContract.Document.COLUMN_LAST_MODIFIED};
        try (Cursor cur = cr.query(q, cols, null, null, null)) {
            while (cur != null && cur.moveToNext()) {
                Entry e = new Entry();
                e.id = cur.getString(0);
                e.dir = DocumentsContract.Document.MIME_TYPE_DIR.equals(cur.getString(2));
                e.size = cur.isNull(3) ? -1 : cur.getLong(3);
                e.modified = cur.isNull(4) ? 0 : cur.getLong(4);
                out.put(cur.getString(1), e);
            }
        }
        return out;
    }

    // The document id of rel ("health/2026-12-13.json"), creating folders on the way when asked.
    private static String find(ContentResolver cr, Uri tree, String rootId, String rel, boolean createDirs) throws Exception {
        String id = rootId;
        String[] parts = rel.split("/");
        for (int i = 0; i < parts.length; i++) {
            Entry e = children(cr, tree, id).get(parts[i]);
            boolean last = i == parts.length - 1;
            if (e == null) {
                if (last || !createDirs) return null;
                Uri made = DocumentsContract.createDocument(cr, DocumentsContract.buildDocumentUriUsingTree(tree, id),
                    DocumentsContract.Document.MIME_TYPE_DIR, parts[i]);
                if (made == null) return null;
                id = DocumentsContract.getDocumentId(made);
            } else {
                id = e.id;
            }
        }
        return id;
    }

    private static void copy(InputStream in, OutputStream out) throws Exception {
        byte[] buf = new byte[65536];
        for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
    }

    // app files -> folder, for files that are new or changed
    private static void mirror(Context c, Uri tree) throws Exception {
        ContentResolver cr = c.getContentResolver();
        String root = find(cr, tree, DocumentsContract.getTreeDocumentId(tree), "LunaLink", true);
        if (root == null) {
            Uri made = DocumentsContract.createDocument(cr, DocumentsContract.buildDocumentUriUsingTree(tree,
                DocumentsContract.getTreeDocumentId(tree)), DocumentsContract.Document.MIME_TYPE_DIR, "LunaLink");
            root = DocumentsContract.getDocumentId(made);
        }
        mirrorDir(cr, tree, root, c.getFilesDir());
    }

    private static void mirrorDir(ContentResolver cr, Uri tree, String dirId, File local) throws Exception {
        File[] files = local.listFiles();
        if (files == null) return;
        Map<String, Entry> have = children(cr, tree, dirId);
        for (File f : files) {
            Entry e = have.get(f.getName());
            if (f.isDirectory()) {
                String id;
                if (e != null && e.dir) id = e.id;
                else {
                    Uri made = DocumentsContract.createDocument(cr, DocumentsContract.buildDocumentUriUsingTree(tree, dirId),
                        DocumentsContract.Document.MIME_TYPE_DIR, f.getName());
                    if (made == null) continue;
                    id = DocumentsContract.getDocumentId(made);
                }
                mirrorDir(cr, tree, id, f);
                continue;
            }
            if (f.getName().endsWith(".tmp")) continue;
            if (e != null && e.size == f.length() && e.modified >= f.lastModified()) continue;  // already there
            Uri doc;
            if (e != null) doc = DocumentsContract.buildDocumentUriUsingTree(tree, e.id);
            else doc = DocumentsContract.createDocument(cr, DocumentsContract.buildDocumentUriUsingTree(tree, dirId),
                "application/octet-stream", f.getName());
            if (doc == null) continue;
            try (InputStream in = new FileInputStream(f); OutputStream out = cr.openOutputStream(doc, "wt")) {
                if (out != null) copy(in, out);
            }
        }
    }

    // folder -> app files, for files the app lacks or has older copies of; returns how many came back
    private static int restore(Context c, Uri tree) throws Exception {
        ContentResolver cr = c.getContentResolver();
        String root = find(cr, tree, DocumentsContract.getTreeDocumentId(tree), "LunaLink", false);
        return root == null ? 0 : restoreDir(cr, tree, root, c.getFilesDir(), true);
    }

    private static int restoreDir(ContentResolver cr, Uri tree, String dirId, File local, boolean top) throws Exception {
        int n = 0;
        local.mkdirs();
        for (Map.Entry<String, Entry> kv : children(cr, tree, dirId).entrySet()) {
            Entry e = kv.getValue();
            File f = new File(local, kv.getKey());
            if (e.dir) {
                n += restoreDir(cr, tree, e.id, f, false);
                continue;
            }
            // settings come back from the folder whatever their age (a fresh install has just written defaults);
            // other files only when the app's copy is missing or older
            boolean settings = kv.getKey().equals("settings.json") && top;
            if (!settings && f.exists() && f.lastModified() >= e.modified) continue;
            File tmp = new File(local, kv.getKey() + ".restore");
            try (InputStream in = cr.openInputStream(DocumentsContract.buildDocumentUriUsingTree(tree, e.id));
                 OutputStream out = new FileOutputStream(tmp)) {
                if (in == null) continue;
                copy(in, out);
            }
            if (tmp.renameTo(f)) n++;
        }
        return n;
    }
}
