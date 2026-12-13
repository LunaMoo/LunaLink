package org.lunamoo.lunalink;

import android.Manifest;
import android.content.ContentValues;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.os.Build;
import android.os.Bundle;
import android.provider.MediaStore;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.TextView;

import androidx.activity.ComponentActivity;
import androidx.camera.core.CameraSelector;
import androidx.camera.core.ImageCapture;
import androidx.camera.core.ImageCaptureException;
import androidx.camera.core.Preview;
import androidx.camera.lifecycle.ProcessCameraProvider;
import androidx.camera.view.PreviewView;
import androidx.core.content.ContextCompat;

import com.google.common.util.concurrent.ListenableFuture;

import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

/**
 * The phone's camera, remote-controlled from the watch: the watch's shutter takes the photo,
 * which goes to the gallery (DCIM/LunaLink).
 */
public class CameraActivity extends ComponentActivity {
    static volatile CameraActivity current;

    private static final int REQ_CAMERA = 4201;

    private PreviewView preview;
    private ImageCapture capture;
    private TextView status;
    private View flash;
    private boolean back = true;
    private int pending;  // burst shots still to take

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        float dp = getResources().getDisplayMetrics().density;

        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);
        preview = new PreviewView(this);
        root.addView(preview, new FrameLayout.LayoutParams(-1, -1));

        flash = new View(this);
        flash.setBackgroundColor(Color.WHITE);
        flash.setAlpha(0f);
        root.addView(flash, new FrameLayout.LayoutParams(-1, -1));

        status = new TextView(this);
        status.setTextColor(Color.WHITE);
        status.setShadowLayer(4, 0, 0, Color.BLACK);
        status.setTextSize(15);
        status.setText(R.string.camera_hint);
        FrameLayout.LayoutParams sp = new FrameLayout.LayoutParams(-2, -2, Gravity.TOP | Gravity.CENTER_HORIZONTAL);
        sp.topMargin = (int) (48 * dp);
        root.addView(status, sp);

        Button shutter = new Button(this);
        GradientDrawable ring = new GradientDrawable();
        ring.setShape(GradientDrawable.OVAL);
        ring.setColor(Color.WHITE);
        ring.setStroke((int) (5 * dp), Color.argb(160, 0, 0, 0));
        shutter.setBackground(ring);
        shutter.setOnClickListener(v -> shoot(1));
        int size = (int) (76 * dp);
        FrameLayout.LayoutParams bp = new FrameLayout.LayoutParams(size, size, Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        bp.bottomMargin = (int) (40 * dp);
        root.addView(shutter, bp);

        Button flip = new Button(this);
        flip.setText("⟲");
        flip.setTextSize(22);
        flip.setOnClickListener(v -> {
            back = !back;
            start();
        });
        FrameLayout.LayoutParams fp = new FrameLayout.LayoutParams((int) (64 * dp), (int) (64 * dp), Gravity.BOTTOM | Gravity.END);
        fp.bottomMargin = (int) (46 * dp);
        fp.rightMargin = (int) (28 * dp);
        root.addView(flip, fp);

        setContentView(root);

        boolean storage = Build.VERSION.SDK_INT >= 29
            || checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED;
        if (checkSelfPermission(Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED && storage) start();
        else if (Build.VERSION.SDK_INT >= 29) requestPermissions(new String[] {Manifest.permission.CAMERA}, REQ_CAMERA);
        else requestPermissions(new String[] {Manifest.permission.CAMERA, Manifest.permission.WRITE_EXTERNAL_STORAGE}, REQ_CAMERA);
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] results) {
        super.onRequestPermissionsResult(requestCode, permissions, results);
        if (requestCode != REQ_CAMERA) return;
        if (checkSelfPermission(Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED) start();
        else {
            status.setText(R.string.camera_no_permission);
        }
    }

    private void start() {
        ListenableFuture<ProcessCameraProvider> f = ProcessCameraProvider.getInstance(this);
        f.addListener(() -> {
            try {
                ProcessCameraProvider provider = f.get();
                Preview p = new Preview.Builder().build();
                p.setSurfaceProvider(preview.getSurfaceProvider());
                capture = new ImageCapture.Builder().setCaptureMode(ImageCapture.CAPTURE_MODE_MINIMIZE_LATENCY).build();
                provider.unbindAll();
                provider.bindToLifecycle(this, back ? CameraSelector.DEFAULT_BACK_CAMERA : CameraSelector.DEFAULT_FRONT_CAMERA, p, capture);
            } catch (Exception e) {
                status.setText(getString(R.string.camera_failed) + " " + e.getMessage());
            }
        }, ContextCompat.getMainExecutor(this));
    }

    void shoot(int count) {
        if (capture == null) return;
        boolean busy = pending > 0;
        pending += Math.max(1, count);
        if (!busy) takeNext();
    }

    private void takeNext() {
        if (pending <= 0 || capture == null) {
            pending = 0;
            return;
        }
        flash.setAlpha(0.8f);
        flash.animate().alpha(0f).setDuration(250).start();
        String name = "LunaLink_" + new SimpleDateFormat("yyyyMMdd_HHmmss_SSS", Locale.US).format(new Date());
        ContentValues cv = new ContentValues();
        cv.put(MediaStore.MediaColumns.DISPLAY_NAME, name);
        cv.put(MediaStore.MediaColumns.MIME_TYPE, "image/jpeg");
        if (Build.VERSION.SDK_INT >= 29) cv.put(MediaStore.MediaColumns.RELATIVE_PATH, "DCIM/LunaLink");
        ImageCapture.OutputFileOptions out =
            new ImageCapture.OutputFileOptions.Builder(getContentResolver(), MediaStore.Images.Media.EXTERNAL_CONTENT_URI, cv).build();
        capture.takePicture(out, ContextCompat.getMainExecutor(this), new ImageCapture.OnImageSavedCallback() {
            @Override
            public void onImageSaved(ImageCapture.OutputFileResults r) {
                status.setText(getString(R.string.camera_saved) + " " + name);
                pending--;
                takeNext();
            }

            @Override
            public void onError(ImageCaptureException e) {
                status.setText(getString(R.string.camera_failed) + " " + e.getMessage());
                pending = 0;
            }
        });
    }

    // The watch is also paired as a Bluetooth input device (HID): its shutter arrives as a key press.
    // Which key is not known yet, so any key but the system ones takes a photo, and its name is shown.
    @Override
    public boolean dispatchKeyEvent(android.view.KeyEvent e) {
        int k = e.getKeyCode();
        boolean system = k == android.view.KeyEvent.KEYCODE_BACK || k == android.view.KeyEvent.KEYCODE_HOME
            || k == android.view.KeyEvent.KEYCODE_APP_SWITCH || k == android.view.KeyEvent.KEYCODE_POWER;
        if (system) return super.dispatchKeyEvent(e);
        if (e.getAction() == android.view.KeyEvent.ACTION_DOWN && e.getRepeatCount() == 0) {
            status.setText(android.view.KeyEvent.keyCodeToString(k));
            shoot(1);
        }
        return true;
    }

    @Override
    protected void onResume() {
        super.onResume();
        current = this;
        PhoneCamera.notifyNative(true);
    }

    @Override
    protected void onPause() {
        if (current == this) current = null;
        PhoneCamera.notifyNative(false);
        super.onPause();
    }
}
