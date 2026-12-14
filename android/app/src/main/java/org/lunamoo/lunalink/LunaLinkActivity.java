package org.lunamoo.lunalink;

import android.Manifest;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.OpenableColumns;

import org.libsdl.app.SDLActivity;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;

/** Hosts the native UI (SDL2 + Dear ImGui) and the Android pieces it needs: permissions and the file picker. */
public class LunaLinkActivity extends SDLActivity {
    static native void nativeOnFile(String name, byte[] data);

    private static final int REQ_PICK = 4101;
    private static final int REQ_BLUETOOTH = 4102;
    private static final int REQ_SAVE = 4103;
    private static byte[] pendingSave;
    private static LunaLinkActivity instance;
    /** The native library is loaded (SDL does it in onCreate): Java may call native methods. */
    static volatile boolean nativeReady = false;

    static LunaLinkActivity instance() { return instance; }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        instance = this;
        nativeReady = true;
        Ble.init(this);
    }

    @Override
    protected void onDestroy() {
        if (instance == this) instance = null;
        super.onDestroy();
    }

    static void askBluetoothPermission() {
        LunaLinkActivity a = instance;
        if (a == null) return;
        a.runOnUiThread(() -> {
            String[] p = Build.VERSION.SDK_INT >= 31
                ? new String[] {Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT}
                : new String[] {Manifest.permission.ACCESS_FINE_LOCATION};
            a.requestPermissions(p, REQ_BLUETOOTH);
        });
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] results) {
        super.onRequestPermissionsResult(requestCode, permissions, results);
        if (requestCode == REQ_BLUETOOTH) Ble.onPermissionResult();
        if (requestCode == Where.REQ_LOCATION && nativeReady) Ble.nativeOnLog(Where.granted() ? "location allowed" : "location not allowed");
    }

    /** Called from native code: the system picker; the chosen file comes back through nativeOnFile. */
    static void pickFile() {
        LunaLinkActivity a = instance;
        if (a == null) return;
        a.runOnUiThread(() -> {
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("*/*");
            try {
                a.startActivityForResult(i, REQ_PICK);
            } catch (Throwable t) {
                Ble.nativeOnLog("no file picker: " + t);
            }
        });
    }

    static native void nativeOnText(int id, String text);

    /**
     * Called from native code: an Android text box in a dialog (paste, selection and the keyboard work as everywhere
     * else, which Dear ImGui's own fields cannot offer on a phone). The text comes back through nativeOnText.
     */
    static void editText(int id, String title, String value, int kind, String ok, String cancel) {
        LunaLinkActivity a = instance;
        if (a == null) return;
        a.runOnUiThread(() -> {
            android.widget.EditText e = new android.widget.EditText(a);
            e.setText(value);
            e.setSelection(e.getText().length());
            int type = android.text.InputType.TYPE_CLASS_TEXT;
            if (kind == 1) type |= android.text.InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD | android.text.InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS;
            if (kind == 2) type |= android.text.InputType.TYPE_TEXT_FLAG_MULTI_LINE | android.text.InputType.TYPE_TEXT_FLAG_CAP_SENTENCES;
            e.setInputType(type);
            if (kind == 2) e.setMinLines(3);
            int pad = (int) (20 * a.getResources().getDisplayMetrics().density);
            android.widget.FrameLayout box = new android.widget.FrameLayout(a);
            box.setPadding(pad, pad / 2, pad, 0);
            box.addView(e);
            android.app.AlertDialog d = new android.app.AlertDialog.Builder(a, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle(title)
                .setView(box)
                .setPositiveButton(ok, (dlg, w) -> nativeOnText(id, e.getText().toString()))
                .setNegativeButton(cancel, null)
                .create();
            d.setOnShowListener(x -> {
                e.requestFocus();
                d.getWindow().setSoftInputMode(android.view.WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE);
            });
            d.show();
        });
    }

    /** Called from native code: the system "save as" screen; the bytes go to the place the user picks. */
    private static final int REQ_CONTACT = 4107;
    private static int contactId;

    /** Called from native code: the system's contact picker (no contacts permission needed); the chosen
     *  contact comes back through nativeOnText(id, "name\nnumber"). */
    static void pickContact(int id) {
        LunaLinkActivity a = instance;
        if (a == null) return;
        contactId = id;
        a.runOnUiThread(() -> {
            try {
                a.startActivityForResult(new Intent(Intent.ACTION_PICK,
                    android.provider.ContactsContract.CommonDataKinds.Phone.CONTENT_URI), REQ_CONTACT);
            } catch (Throwable t) {
                Ble.nativeOnLog("contacts: " + t);
            }
        });
    }

    static void saveFile(String name, byte[] data) {
        LunaLinkActivity a = instance;
        if (a == null) return;
        a.runOnUiThread(() -> {
            pendingSave = data;
            Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("application/octet-stream");
            i.putExtra(Intent.EXTRA_TITLE, name);
            try {
                a.startActivityForResult(i, REQ_SAVE);
            } catch (Throwable t) {
                Ble.nativeOnLog("no save screen: " + t);
            }
        });
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == Storage.REQ_FOLDER) {
            if (resultCode == RESULT_OK && data != null && data.getData() != null) Storage.onPicked(this, data.getData());
            return;
        }
        if (requestCode == REQ_CONTACT) {
            if (resultCode != RESULT_OK || data == null || data.getData() == null) return;
            String[] cols = {android.provider.ContactsContract.CommonDataKinds.Phone.DISPLAY_NAME,
                             android.provider.ContactsContract.CommonDataKinds.Phone.NUMBER};
            try (android.database.Cursor c = getContentResolver().query(data.getData(), cols, null, null, null)) {
                if (c != null && c.moveToFirst() && nativeReady)
                    nativeOnText(contactId, c.getString(0) + "\n" + c.getString(1).replace(" ", "").replace("-", ""));
            } catch (Throwable t) {
                Ble.nativeOnLog("contacts: " + t);
            }
            return;
        }
        if (requestCode == REQ_SAVE) {
            byte[] bytes = pendingSave;
            pendingSave = null;
            if (resultCode != RESULT_OK || data == null || data.getData() == null || bytes == null) return;
            Uri uri = data.getData();
            new Thread(() -> {
                try (java.io.OutputStream out = getContentResolver().openOutputStream(uri)) {
                    if (out == null) throw new java.io.IOException("cannot open");
                    out.write(bytes);
                    Ble.nativeOnLog("saved " + displayName(uri));
                } catch (Throwable t) {
                    Ble.nativeOnLog("saving: " + t);
                }
            }, "save").start();
            return;
        }
        if (requestCode != REQ_PICK || resultCode != RESULT_OK || data == null || data.getData() == null) return;
        Uri uri = data.getData();
        new Thread(() -> {
            String name = displayName(uri);
            try (InputStream in = getContentResolver().openInputStream(uri)) {
                if (in == null) throw new java.io.IOException("cannot open");
                ByteArrayOutputStream out = new ByteArrayOutputStream();
                byte[] buf = new byte[65536];
                for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
                nativeOnFile(name, out.toByteArray());
            } catch (Throwable t) {
                Ble.nativeOnLog("reading " + name + ": " + t);
            }
        }, "pick").start();
    }

    private String displayName(Uri uri) {
        try (Cursor c = getContentResolver().query(uri, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                String n = c.getString(0);
                if (n != null) return n;
            }
        } catch (Throwable ignored) {
        }
        String p = uri.getLastPathSegment();
        return p == null ? "file" : p;
    }
}
