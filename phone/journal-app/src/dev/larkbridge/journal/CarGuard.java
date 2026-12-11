package dev.larkbridge.journal;

import android.content.Context;
import android.media.AudioDeviceInfo;
import android.media.AudioManager;

import java.util.ArrayList;
import java.util.List;

/** Tells the phone-mic journal when the car owns the microphone path. */
final class CarGuard {
    /** The bridge's Bluetooth name starts with this (JournalService ignores other devices' actions). */
    private static final String BRIDGE_PREFIX = "LarkBridge";

    private CarGuard() {}

    /** Why a phone-mic session must not start, or null when the car is not in use. */
    static String reason(Context ctx) {
        JournalService s = JournalService.instance;
        if (s != null && s.isCarSessionActive()) return "a car journal is recording";
        AudioManager am = ctx.getSystemService(AudioManager.class);
        List<AudioDeviceInfo> devices = new ArrayList<>(am.getAvailableCommunicationDevices());
        for (AudioDeviceInfo d : am.getDevices(AudioManager.GET_DEVICES_ALL)) devices.add(d);
        for (AudioDeviceInfo d : devices) {
            int type = d.getType();
            boolean bluetooth = type == AudioDeviceInfo.TYPE_BLUETOOTH_SCO
                    || type == AudioDeviceInfo.TYPE_BLUETOOTH_A2DP || type == AudioDeviceInfo.TYPE_BLE_HEADSET;
            if (bluetooth && String.valueOf(d.getProductName()).startsWith(BRIDGE_PREFIX)) {
                return "the car bridge is connected";
            }
        }
        return null;
    }
}
