package dev.larkbridge.journal;

import android.content.ComponentName;
import android.content.Context;
import android.net.Uri;
import android.os.Bundle;
import android.telecom.Connection;
import android.telecom.ConnectionRequest;
import android.telecom.ConnectionService;
import android.telecom.DisconnectCause;
import android.telecom.PhoneAccount;
import android.telecom.PhoneAccountHandle;
import android.telecom.TelecomManager;

/**
 * The journal's "call": self-managed, dials no one. Telecom routes its audio to the active
 * Bluetooth hands-free device (the bridge) over SCO, which is how the app gets the car's mic.
 */
public final class JournalConnectionService extends ConnectionService {
    static final Uri ADDRESS = Uri.fromParts(PhoneAccount.SCHEME_SIP, "journal@larkbridge.invalid", null);
    private static final String ACCOUNT_ID = "larkbridge-journal";

    static PhoneAccountHandle handle(Context ctx) {
        return new PhoneAccountHandle(new ComponentName(ctx, JournalConnectionService.class), ACCOUNT_ID);
    }

    @SuppressWarnings("deprecation")
    static void register(Context ctx) {
        PhoneAccount account = PhoneAccount.builder(handle(ctx), "LarkBridge Journal")
                .setCapabilities(PhoneAccount.CAPABILITY_SELF_MANAGED)
                .addSupportedUriScheme(PhoneAccount.SCHEME_SIP)
                .setShortDescription("Voice journal recording; dials no one")
                .build();
        ctx.getSystemService(TelecomManager.class).registerPhoneAccount(account);
    }

    /** Places the call; JournalService gets the connection in onConnection(). */
    static boolean place(Context ctx) {
        TelecomManager tm = ctx.getSystemService(TelecomManager.class);
        register(ctx);
        PhoneAccountHandle h = handle(ctx);
        if (!tm.isOutgoingCallPermitted(h)) {
            J.log("call_not_permitted");
            return false;
        }
        Bundle extras = new Bundle();
        extras.putParcelable(TelecomManager.EXTRA_PHONE_ACCOUNT_HANDLE, h);
        extras.putBoolean(TelecomManager.EXTRA_START_CALL_WITH_SPEAKERPHONE, false);
        tm.placeCall(ADDRESS, extras);
        return true;
    }

    @Override
    public Connection onCreateOutgoingConnection(PhoneAccountHandle account, ConnectionRequest request) {
        JournalService s = JournalService.instance;
        if (s == null) {
            J.log("call_without_service");
            return Connection.createFailedConnection(new DisconnectCause(DisconnectCause.ERROR, "service stopped"));
        }
        if (!s.ensureMicrophoneForCarSession()) {
            J.log("call_refused_no_mic");
            s.onConnectionGone(null, "microphone blocked after reboot/update — open LarkBridge Journal once");
            return Connection.createFailedConnection(new DisconnectCause(DisconnectCause.ERROR, "microphone blocked"));
        }
        JournalConnection c = new JournalConnection(this);
        c.setActive();
        s.onConnection(c);
        return c;
    }

    @Override
    public void onCreateOutgoingConnectionFailed(PhoneAccountHandle account, ConnectionRequest request) {
        J.log("call_failed");
        JournalService s = JournalService.instance;
        if (s != null) s.onConnectionGone(null, "telecom refused the call");
    }

    @Override
    public Connection onCreateIncomingConnection(PhoneAccountHandle account, ConnectionRequest request) {
        return Connection.createFailedConnection(new DisconnectCause(DisconnectCause.REJECTED));
    }
}
