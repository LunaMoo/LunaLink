package org.lunamoo.lunalink;

import android.content.Context;
import android.content.pm.PackageManager;
import android.health.connect.HealthConnectException;
import android.health.connect.HealthConnectManager;
import android.health.connect.HealthPermissions;
import android.health.connect.InsertRecordsResponse;
import android.health.connect.datatypes.ActiveCaloriesBurnedRecord;
import android.health.connect.datatypes.Device;
import android.health.connect.datatypes.DistanceRecord;
import android.health.connect.datatypes.HeartRateRecord;
import android.health.connect.datatypes.HeartRateVariabilityRmssdRecord;
import android.health.connect.datatypes.Metadata;
import android.health.connect.datatypes.OxygenSaturationRecord;
import android.health.connect.datatypes.Record;
import android.health.connect.datatypes.SleepSessionRecord;
import android.health.connect.datatypes.StepsRecord;
import android.health.connect.datatypes.units.Energy;
import android.health.connect.datatypes.units.Length;
import android.health.connect.datatypes.units.Percentage;
import android.os.OutcomeReceiver;


import org.json.JSONArray;
import org.json.JSONObject;

import java.time.Instant;
import java.time.LocalDate;
import java.time.LocalTime;
import java.time.ZoneId;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.Executors;

@android.annotation.TargetApi(34)
final class HealthConnectWriter {
    private HealthConnectWriter() {}

    static final String[] PERMISSIONS = {
        HealthPermissions.WRITE_STEPS,
        HealthPermissions.WRITE_DISTANCE,
        HealthPermissions.WRITE_ACTIVE_CALORIES_BURNED,
        HealthPermissions.WRITE_HEART_RATE,
        HealthPermissions.WRITE_SLEEP,
        HealthPermissions.WRITE_OXYGEN_SATURATION,
        HealthPermissions.WRITE_HEART_RATE_VARIABILITY,
    };

    static boolean available(Context c) {
        return c.getSystemService(HealthConnectManager.class) != null;
    }

    static boolean granted(Context c) {
        for (String p : PERMISSIONS)
            if (c.checkSelfPermission(p) != PackageManager.PERMISSION_GRANTED) return false;
        return true;
    }

    private static final Device WATCH = new Device.Builder()
        .setType(Device.DEVICE_TYPE_WATCH).setManufacturer("realme").setModel("Watch S5").build();

    // A fixed id per sample: writing the same day again replaces the records instead of adding copies.
    private static Metadata meta(String id) {
        return new Metadata.Builder()
            .setClientRecordId("lunalink-" + id)
            .setClientRecordVersion(System.currentTimeMillis())
            .setDevice(WATCH)
            .build();
    }

    static void write(Context ctx, String json) {
        HealthConnectManager hc = ctx.getSystemService(HealthConnectManager.class);
        if (hc == null || !granted(ctx)) return;
        List<Record> records;
        String date;
        try {
            JSONObject day = new JSONObject(json);
            date = day.getString("date");
            records = build(day, date);
        } catch (Exception e) {
            Ble.nativeOnLog("Health Connect: " + e);
            return;
        }
        if (records.isEmpty()) return;
        for (int i = 0; i < records.size(); i += 1000) {
            List<Record> part = records.subList(i, Math.min(records.size(), i + 1000));
            hc.insertRecords(new ArrayList<>(part), Executors.newSingleThreadExecutor(),
                new OutcomeReceiver<InsertRecordsResponse, HealthConnectException>() {
                    @Override
                    public void onResult(InsertRecordsResponse r) {
                        Ble.nativeOnLog("Health Connect: " + date + ", " + r.getRecords().size() + " records");
                    }

                    @Override
                    public void onError(HealthConnectException e) {
                        Ble.nativeOnLog("Health Connect " + date + ": " + e.getMessage());
                    }
                });
        }
    }

    private static List<Record> build(JSONObject day, String date) throws Exception {
        ZoneId zone = ZoneId.systemDefault();
        Instant midnight = LocalDate.parse(date).atStartOfDay(zone).toInstant();
        Instant now = Instant.now();
        List<Record> out = new ArrayList<>();

        JSONObject act = day.optJSONObject("activity");
        if (act != null) {  // items: [start minute, steps, kcal, metres], interval minutes
            int step = Math.max(1, act.optInt("interval", 15));
            JSONArray items = act.optJSONArray("items");
            for (int i = 0; items != null && i < items.length(); i++) {
                JSONArray it = items.getJSONArray(i);
                int min = it.getInt(0);
                Instant a = midnight.plusSeconds(min * 60L), b = a.plusSeconds(step * 60L);
                if (!a.isBefore(now)) continue;
                if (b.isAfter(now)) b = now;
                String id = date + "-" + min;
                if (it.getInt(1) > 0) out.add(new StepsRecord.Builder(meta("steps-" + id), a, b, it.getInt(1)).build());
                if (it.getInt(3) > 0)
                    out.add(new DistanceRecord.Builder(meta("dist-" + id), a, b, Length.fromMeters(it.getInt(3))).build());
                if (it.getInt(2) > 0)
                    out.add(new ActiveCaloriesBurnedRecord.Builder(meta("kcal-" + id), a, b,
                        Energy.fromCalories(it.getInt(2) * 1000.0)).build());
            }
        }

        JSONObject heart = day.optJSONObject("heart");
        if (heart != null) {  // samples: [second of the day, bpm]; one record per hour
            JSONArray s = heart.optJSONArray("samples");
            List<HeartRateRecord.HeartRateSample> hour = new ArrayList<>();
            int curHour = -1;
            Instant first = null, last = null;
            for (int i = 0; s != null && i <= s.length(); i++) {
                int sec = -1, bpm = 0;
                if (i < s.length()) {
                    sec = s.getJSONArray(i).getInt(0);
                    bpm = s.getJSONArray(i).getInt(1);
                }
                int h = sec < 0 ? -2 : sec / 3600;
                if (h != curHour && !hour.isEmpty()) {
                    out.add(new HeartRateRecord.Builder(meta("hr-" + date + "-" + curHour), first, last.plusSeconds(1), hour).build());
                    hour = new ArrayList<>();
                }
                if (sec < 0) break;
                curHour = h;
                Instant t = midnight.plusSeconds(sec);
                if (bpm < 1 || bpm > 300 || !t.isBefore(now)) continue;
                if (hour.isEmpty()) first = t;
                last = t;
                hour.add(new HeartRateRecord.HeartRateSample(bpm, t));
            }
        }

        JSONObject sleep = day.optJSONObject("sleep");
        if (sleep != null && sleep.has("fellAsleepDate")) {  // stages: [1 awake / 2 light / 3 deep / 4 REM, minutes]
            Instant start = LocalDate.parse(sleep.getString("fellAsleepDate"))
                .atTime(LocalTime.parse(sleep.getString("fellAsleep"))).atZone(zone).toInstant();
            JSONArray st = sleep.optJSONArray("stages");
            List<SleepSessionRecord.Stage> stages = new ArrayList<>();
            Instant t = start;
            for (int i = 0; st != null && i < st.length(); i++) {
                int kind = st.getJSONArray(i).getInt(0), min = st.getJSONArray(i).getInt(1);
                Instant e = t.plusSeconds(min * 60L);
                int type = kind == 1 ? SleepSessionRecord.StageType.STAGE_TYPE_AWAKE
                         : kind == 3 ? SleepSessionRecord.StageType.STAGE_TYPE_SLEEPING_DEEP
                         : kind == 4 ? SleepSessionRecord.StageType.STAGE_TYPE_SLEEPING_REM
                         : SleepSessionRecord.StageType.STAGE_TYPE_SLEEPING_LIGHT;
                if (min > 0) stages.add(new SleepSessionRecord.Stage(t, e, type));
                t = e;
            }
            if (t.isAfter(start) && !t.isAfter(now))
                out.add(new SleepSessionRecord.Builder(meta("sleep-" + date), start, t).setStages(stages).build());
        }

        JSONObject o2 = day.optJSONObject("spo2");
        JSONArray so = o2 == null ? null : o2.optJSONArray("samples");
        for (int i = 0; so != null && i < so.length(); i++) {  // [minute of the day, percent]
            int min = so.getJSONArray(i).getInt(0), v = so.getJSONArray(i).getInt(1);
            Instant at = midnight.plusSeconds(min * 60L);
            if (v >= 50 && v <= 100 && at.isBefore(now))
                out.add(new OxygenSaturationRecord.Builder(meta("spo2-" + date + "-" + min), at, Percentage.fromValue(v)).build());
        }

        JSONObject hrv = day.optJSONObject("hrv");
        JSONArray sh = hrv == null ? null : hrv.optJSONArray("samples");
        for (int i = 0; sh != null && i < sh.length(); i++) {  // [minute of the day, ms]
            int min = sh.getJSONArray(i).getInt(0), v = sh.getJSONArray(i).getInt(1);
            Instant at = midnight.plusSeconds(min * 60L);
            if (v >= 1 && v <= 200 && at.isBefore(now))
                out.add(new HeartRateVariabilityRmssdRecord.Builder(meta("hrv-" + date + "-" + min), at, v).build());
        }
        return out;
    }
}
