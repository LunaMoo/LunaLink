package org.lunamoo.lunalink;

import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothManager;
import android.bluetooth.BluetoothSocket;
import android.content.Context;

import java.io.InputStream;
import java.io.OutputStream;
import java.util.Arrays;
import java.util.UUID;

/**
 * The watch system's (Glyphix) own channel: Bluetooth Classic RFCOMM to the watch's service
 * 23121567-6c79-7068-6978-00805f9b34fb, used by its mini apps (WhatsApp replies, network, location).
 * The watch's Classic address is the same as its BLE one.
 */
final class GlyphixLink {
    private GlyphixLink() {}

    static final UUID SERVICE = UUID.fromString("23121567-6c79-7068-6978-00805f9b34fb");
    static native void nativeOnData(byte[] data);
    static native void nativeOnState(boolean up);

    private static volatile BluetoothSocket socket;
    private static volatile OutputStream out;
    private static volatile String target;
    private static Thread worker;

    /** Called from native code: keep a link to this watch (reconnecting while it is wanted). */
    static synchronized void open(String address) {
        target = address;
        if (worker != null && worker.isAlive()) return;
        worker = new Thread(GlyphixLink::run, "glyphix");
        worker.start();
    }

    static synchronized void close() {
        target = null;
        closeSocket();
    }

    static boolean write(byte[] data) {
        OutputStream o = out;
        if (o == null) return false;
        try {
            synchronized (GlyphixLink.class) {
                o.write(data);
                o.flush();
            }
            return true;
        } catch (Throwable t) {
            closeSocket();
            return false;
        }
    }

    private static void closeSocket() {
        BluetoothSocket s = socket;
        socket = null;
        out = null;
        try {
            if (s != null) s.close();
        } catch (Throwable ignored) {
        }
    }

    @SuppressWarnings("MissingPermission")
    private static void run() {
        int wait = 2000;
        while (target != null) {
            String addr = target;
            try {
                LunaLinkActivity a = LunaLinkActivity.instance();
                if (a == null) throw new IllegalStateException("no activity");
                BluetoothManager m = (BluetoothManager) a.getSystemService(Context.BLUETOOTH_SERVICE);
                BluetoothAdapter ad = m.getAdapter();
                BluetoothDevice d = ad.getRemoteDevice(addr);
                ad.cancelDiscovery();
                BluetoothSocket s = d.createRfcommSocketToServiceRecord(SERVICE);
                s.connect();
                socket = s;
                out = s.getOutputStream();
                wait = 2000;
                if (LunaLinkActivity.nativeReady) nativeOnState(true);
                InputStream in = s.getInputStream();
                byte[] buf = new byte[4096];
                for (int n; (n = in.read(buf)) > 0; )
                    if (LunaLinkActivity.nativeReady) nativeOnData(Arrays.copyOf(buf, n));
            } catch (Throwable t) {
                if (wait == 2000 && LunaLinkActivity.nativeReady) Ble.nativeOnLog("watch apps link: " + t.getMessage());
            }
            boolean was = socket != null;
            closeSocket();
            if (was && LunaLinkActivity.nativeReady) nativeOnState(false);
            try {
                Thread.sleep(wait);
            } catch (InterruptedException e) {
                return;
            }
            wait = Math.min(wait * 2, 60000);
        }
    }
}
