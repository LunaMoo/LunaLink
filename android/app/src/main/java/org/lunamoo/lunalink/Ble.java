package org.lunamoo.lunalink;

import android.Manifest;
import android.annotation.SuppressLint;
import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothGatt;
import android.bluetooth.BluetoothGattCallback;
import android.bluetooth.BluetoothGattCharacteristic;
import android.bluetooth.BluetoothGattDescriptor;
import android.bluetooth.BluetoothGattService;
import android.bluetooth.BluetoothManager;
import android.bluetooth.BluetoothProfile;
import android.bluetooth.BluetoothStatusCodes;
import android.bluetooth.le.BluetoothLeScanner;
import android.bluetooth.le.ScanCallback;
import android.bluetooth.le.ScanResult;
import android.bluetooth.le.ScanSettings;
import android.content.Context;
import android.content.pm.PackageManager;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;

import java.util.Set;
import java.util.UUID;
import java.util.concurrent.Semaphore;
import java.util.concurrent.TimeUnit;

/**
 * Bluetooth LE link to the watch for the native code (src/app/platform_android.cpp).
 * Everything GATT runs on the main thread except write(), which the native worker thread calls and which
 * blocks until Android reports the write done. Notifications go straight to native code.
 */
@SuppressLint("MissingPermission")
public final class Ble {
    static native void nativeOnDevice(String address, String name, int rssi, boolean bonded);
    static native void nativeOnState(int state, int mtu, String note);  // 0 off, 1 connecting, 2 connected
    static native void nativeOnNotify(int channel, byte[] data);  // 0: 0x0AF7, 1: 0x0AF2 (bulk)
    static native void nativeOnLog(String text);

    private static final UUID SERVICE = UUID.fromString("00000af0-0000-1000-8000-00805f9b34fb");
    private static final UUID WRITE = UUID.fromString("00000af6-0000-1000-8000-00805f9b34fb");
    private static final UUID NOTIFY = UUID.fromString("00000af7-0000-1000-8000-00805f9b34fb");
    private static final UUID NOTIFY_BULK = UUID.fromString("00000af2-0000-1000-8000-00805f9b34fb");
    private static final UUID CCCD = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb");

    private static Context ctx;
    private static Handler main;
    private static BluetoothGatt gatt;
    private static BluetoothGattCharacteristic writeChar, notifyChar, bulkChar;
    private static final java.util.ArrayDeque<BluetoothGattCharacteristic> toEnable = new java.util.ArrayDeque<>();
    private static volatile boolean ready;
    private static volatile int mtu = 23;
    private static String target;          // the watch we want to stay connected to (null after Disconnect)
    private static String pendingTarget;   // waiting for the Bluetooth permission
    private static boolean pendingScan;    // a search asked for before the permission was given
    private static int attempt;
    private static boolean discovering;
    private static ScanCallback scanCb;

    private static final Object writeLock = new Object();
    private static final Semaphore written = new Semaphore(0);
    private static volatile int writeStatus;

    private Ble() {}

    static void init(Context c) {
        ctx = c.getApplicationContext();
        main = new Handler(Looper.getMainLooper());
    }

    private static void log(String s) {
        try {
            nativeOnLog(s);
        } catch (Throwable ignored) {
        }
    }

    static boolean hasPermission() {
        if (Build.VERSION.SDK_INT >= 31)
            return ctx.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) == PackageManager.PERMISSION_GRANTED
                && ctx.checkSelfPermission(Manifest.permission.BLUETOOTH_SCAN) == PackageManager.PERMISSION_GRANTED;
        return ctx.checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED;
    }

    private static BluetoothAdapter adapter() {
        BluetoothManager m = (BluetoothManager) ctx.getSystemService(Context.BLUETOOTH_SERVICE);
        return m == null ? null : m.getAdapter();
    }

    private static boolean usable() {
        if (!hasPermission()) {
            LunaLinkActivity.askBluetoothPermission();
            return false;
        }
        BluetoothAdapter a = adapter();
        if (a == null || !a.isEnabled()) {
            log("Bluetooth is off");
            nativeOnState(0, 0, "Bluetooth is off");
            return false;
        }
        return true;
    }

    /** The permission dialog closed. */
    static void onPermissionResult() {
        if (hasPermission() && pendingScan) {
            pendingScan = false;
            startScan();  // the search the permission dialog interrupted
        }
        if (!hasPermission()) pendingScan = false;
        if (hasPermission() && pendingTarget != null) {
            String t = pendingTarget;
            pendingTarget = null;
            connect(t);
        }
    }

    // ------------------------------------------------------------------ scan
    static void startScan() {
        main.post(() -> {
            if (!hasPermission()) pendingScan = true;
            if (!usable()) return;
            BluetoothAdapter a = adapter();
            try {
                Set<BluetoothDevice> bonded = a.getBondedDevices();
                if (bonded != null)
                    for (BluetoothDevice d : bonded) nativeOnDevice(d.getAddress(), nameOf(d), 0, true);
                // a watch connected to another app stops advertising: list connected GATT peers too
                BluetoothManager m = (BluetoothManager) ctx.getSystemService(Context.BLUETOOTH_SERVICE);
                for (BluetoothDevice d : m.getConnectedDevices(BluetoothProfile.GATT))
                    nativeOnDevice(d.getAddress(), nameOf(d), 0, d.getBondState() == BluetoothDevice.BOND_BONDED);
            } catch (Throwable t) {
                log("bonded list: " + t);
            }
            BluetoothLeScanner s = a.getBluetoothLeScanner();
            if (s == null) return;
            stopScanNow();
            scanCb = new ScanCallback() {
                @Override
                public void onScanResult(int type, ScanResult r) {
                    BluetoothDevice d = r.getDevice();
                    String n = r.getScanRecord() != null ? r.getScanRecord().getDeviceName() : null;
                    if (n == null) n = nameOf(d);
                    nativeOnDevice(d.getAddress(), n == null ? "" : n, r.getRssi(), d.getBondState() == BluetoothDevice.BOND_BONDED);
                }

                @Override
                public void onScanFailed(int code) {
                    log("scan failed: " + code);
                }
            };
            ScanSettings st = new ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build();
            try {
                s.startScan(null, st, scanCb);
            } catch (Throwable t) {
                log("scan: " + t);
            }
            main.postDelayed(Ble::stopScanNow, 30000);
        });
    }

    static void stopScan() {
        main.post(Ble::stopScanNow);
    }

    private static void stopScanNow() {
        if (scanCb == null) return;
        try {
            BluetoothLeScanner s = adapter().getBluetoothLeScanner();
            if (s != null) s.stopScan(scanCb);
        } catch (Throwable ignored) {
        }
        scanCb = null;
    }

    private static String nameOf(BluetoothDevice d) {
        try {
            String n = d.getName();
            return n == null ? "" : n;
        } catch (Throwable t) {
            return "";
        }
    }

    // ------------------------------------------------------------------ connection
    static void connect(String address) {
        main.post(() -> {
            if (!hasPermission()) {
                pendingTarget = address;
                LunaLinkActivity.askBluetoothPermission();
                return;
            }
            if (!usable()) return;
            target = address;
            attempt = 0;
            open();
        });
    }

    static void disconnect() {
        main.post(() -> {
            target = null;
            main.removeCallbacks(timeout);
            if (gatt != null && ready) gatt.disconnect();  // onConnectionStateChange finishes it
            else lost("Disconnected");
        });
    }

    private static final Runnable timeout = () -> {
        if (ready || target == null) return;
        log("connect attempt " + attempt + " timed out");
        retryOrGiveUp("Could not connect");
    };

    // status 133 is Android's catch-all GATT failure: retry, and from the third attempt let Android wait for the
    // watch (autoConnect), which also brings the link back by itself when the watch returns in range
    private static void open() {
        close();
        attempt++;
        boolean auto = attempt >= 3;
        BluetoothDevice d;
        try {
            d = adapter().getRemoteDevice(target);
        } catch (Throwable t) {
            lost("Bad address " + target);
            return;
        }
        nativeOnState(1, 0, attempt > 1 ? "Connecting, attempt " + attempt : "");
        discovering = false;
        gatt = d.connectGatt(ctx, auto, callback, BluetoothDevice.TRANSPORT_LE);
        main.removeCallbacks(timeout);
        if (!auto) main.postDelayed(timeout, 12000);  // autoConnect waits as long as it takes
    }

    private static void retryOrGiveUp(String why) {
        if (target != null && attempt < 4) {
            main.postDelayed(() -> {
                if (target != null && !ready) open();
            }, 800);
        } else if (target != null) {
            attempt = 2;  // keep waiting in the background with autoConnect
            main.postDelayed(() -> {
                if (target != null && !ready) open();
            }, 3000);
            nativeOnState(1, 0, why + ": waiting for the watch");
        } else {
            lost(why);
        }
    }

    private static void close() {
        ready = false;
        if (gatt != null) {
            try {
                gatt.close();
            } catch (Throwable ignored) {
            }
            gatt = null;
        }
        writeChar = notifyChar = bulkChar = null;
        toEnable.clear();
        writeStatus = -1;
        written.release();  // wake a writer that waits
    }

    private static void lost(String note) {
        close();
        nativeOnState(0, 0, note);
    }

    private static final BluetoothGattCallback callback = new BluetoothGattCallback() {
        @Override
        public void onConnectionStateChange(BluetoothGatt g, int status, int state) {
            main.post(() -> {
                if (g != gatt) return;
                if (state == BluetoothProfile.STATE_CONNECTED) {
                    main.removeCallbacks(timeout);
                    // some phones fail GATT requests made right after connecting
                    main.postDelayed(() -> {
                        if (g != gatt) return;
                        if (!g.requestMtu(517)) discover(g);
                        main.postDelayed(() -> discover(g), 3000);  // no MTU answer: go on anyway
                    }, 600);
                } else if (state == BluetoothProfile.STATE_DISCONNECTED) {
                    boolean was = ready;
                    close();
                    if (target == null) {
                        nativeOnState(0, 0, "Disconnected");
                    } else if (was) {
                        log("link lost (status " + status + "), reconnecting");
                        attempt = 2;  // straight to autoConnect
                        open();
                    } else {
                        log("connect attempt " + attempt + " failed (status " + status + ")");
                        retryOrGiveUp("Could not connect (status " + status + ")");
                    }
                }
            });
        }

        @Override
        public void onMtuChanged(BluetoothGatt g, int m, int status) {
            main.post(() -> {
                if (status == BluetoothGatt.GATT_SUCCESS) mtu = m;
                discover(g);
            });
        }

        @Override
        public void onServicesDiscovered(BluetoothGatt g, int status) {
            main.post(() -> {
                if (g != gatt) return;
                if (!findCharacteristics(g)) {
                    log("the watch service (0x0AF0) was not found");
                    target = null;
                    g.disconnect();
                    return;
                }
                toEnable.clear();
                toEnable.add(notifyChar);
                if (bulkChar != null) toEnable.add(bulkChar);
                enableNext(g);
            });
        }

        @Override
        public void onDescriptorWrite(BluetoothGatt g, BluetoothGattDescriptor d, int status) {
            main.post(() -> {
                if (g == gatt) enableNext(g);
            });
        }

        @Override
        public void onCharacteristicWrite(BluetoothGatt g, BluetoothGattCharacteristic c, int status) {
            writeStatus = status;
            written.release();
        }

        @Override
        public void onCharacteristicChanged(BluetoothGatt g, BluetoothGattCharacteristic c, byte[] value) {
            nativeOnNotify(channelOf(c), value.clone());  // Android 13+
        }

        @Override
        @SuppressWarnings("deprecation")
        public void onCharacteristicChanged(BluetoothGatt g, BluetoothGattCharacteristic c) {
            if (Build.VERSION.SDK_INT >= 33) return;  // the call above handles it
            byte[] v = c.getValue();
            nativeOnNotify(channelOf(c), v == null ? new byte[0] : v.clone());
        }
    };

    private static int channelOf(BluetoothGattCharacteristic c) {
        return NOTIFY_BULK.equals(c.getUuid()) ? 1 : 0;
    }

    // Turns notifications on one characteristic at a time (GATT runs one descriptor write at once).
    @SuppressWarnings("deprecation")
    private static void enableNext(BluetoothGatt g) {
        while (!toEnable.isEmpty()) {
            BluetoothGattCharacteristic c = toEnable.poll();
            g.setCharacteristicNotification(c, true);
            BluetoothGattDescriptor d = c.getDescriptor(CCCD);
            if (d == null) continue;
            boolean ok;
            if (Build.VERSION.SDK_INT >= 33)
                ok = g.writeDescriptor(d, BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE) == BluetoothStatusCodes.SUCCESS;
            else {
                d.setValue(BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE);
                ok = g.writeDescriptor(d);
            }
            if (ok) return;  // onDescriptorWrite continues
            log("could not enable notifications on " + c.getUuid());
        }
        becomeReady();
    }

    private static void discover(BluetoothGatt g) {
        if (g != gatt || discovering) return;
        discovering = true;
        if (!g.discoverServices()) {
            log("service discovery could not start");
            g.disconnect();
        }
    }

    private static boolean findCharacteristics(BluetoothGatt g) {
        BluetoothGattService s = g.getService(SERVICE);
        if (s != null) {
            writeChar = s.getCharacteristic(WRITE);
            notifyChar = s.getCharacteristic(NOTIFY);
            bulkChar = s.getCharacteristic(NOTIFY_BULK);
        }
        return writeChar != null && notifyChar != null;
    }

    private static void becomeReady() {
        if (ready) return;
        ready = true;
        attempt = 0;
        if (Build.VERSION.SDK_INT >= 21 && gatt != null) gatt.requestConnectionPriority(BluetoothGatt.CONNECTION_PRIORITY_HIGH);
        log("connected, MTU " + mtu);
        nativeOnState(2, mtu, "");
    }

    // ------------------------------------------------------------------ writes (native worker thread)
    @SuppressWarnings("deprecation")
    static boolean write(byte[] data, boolean noResponse) {
        synchronized (writeLock) {
            int type = noResponse ? BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE : BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT;
            for (int tries = 0; tries < 200; tries++) {
                BluetoothGatt g = gatt;
                BluetoothGattCharacteristic c = writeChar;
                if (!ready || g == null || c == null) return false;
                written.drainPermits();
                boolean started;
                if (Build.VERSION.SDK_INT >= 33) {
                    int r = g.writeCharacteristic(c, data, type);
                    started = r == BluetoothStatusCodes.SUCCESS;
                    if (r == BluetoothStatusCodes.ERROR_GATT_WRITE_REQUEST_BUSY) {
                        sleep(5);
                        continue;
                    }
                } else {
                    c.setWriteType(type);
                    c.setValue(data);
                    started = g.writeCharacteristic(c);
                    if (!started) {  // the stack is still busy with the previous one
                        sleep(5);
                        continue;
                    }
                }
                if (!started) return false;
                try {
                    if (!written.tryAcquire(8, TimeUnit.SECONDS)) return false;
                } catch (InterruptedException e) {
                    return false;
                }
                return writeStatus == BluetoothGatt.GATT_SUCCESS;
            }
            return false;
        }
    }

    private static void sleep(long ms) {
        try {
            Thread.sleep(ms);
        } catch (InterruptedException ignored) {
        }
    }
}
