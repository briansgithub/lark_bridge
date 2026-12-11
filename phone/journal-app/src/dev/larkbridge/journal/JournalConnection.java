package dev.larkbridge.journal;

import android.content.Context;
import android.telecom.CallAudioState;
import android.telecom.Connection;
import android.telecom.DisconnectCause;
import android.telecom.TelecomManager;

/** The journal call. Ends locally (session over) or from outside (Telecom, Bluetooth hang-up). */
final class JournalConnection extends Connection {
    private boolean gone;

    JournalConnection(Context ctx) {
        setConnectionProperties(PROPERTY_SELF_MANAGED);
        setConnectionCapabilities(CAPABILITY_MUTE);
        setAudioModeIsVoip(true);
        setAddress(JournalConnectionService.ADDRESS, TelecomManager.PRESENTATION_ALLOWED);
        setCallerDisplayName("LarkBridge Journal", TelecomManager.PRESENTATION_ALLOWED);
    }

    /** Session over: disconnect without telling the service again. */
    void endLocal() {
        if (gone) return;
        gone = true;
        setDisconnected(new DisconnectCause(DisconnectCause.LOCAL, "journal saved"));
        destroy();
    }

    private void endRemote(String why) {
        if (gone) return;
        gone = true;
        setDisconnected(new DisconnectCause(DisconnectCause.LOCAL, why));
        destroy();
        JournalService s = JournalService.instance;
        if (s != null) s.onConnectionGone(this, why);
    }

    @Override public void onDisconnect() { endRemote("call disconnected"); }

    @Override public void onAbort() { endRemote("call aborted"); }

    @Override
    @SuppressWarnings("deprecation")
    public void onCallAudioStateChanged(CallAudioState state) {
        J.log("call_audio_state", "route", CallAudioState.audioRouteToString(state.getRoute()),
                "muted", state.isMuted());
    }
}
