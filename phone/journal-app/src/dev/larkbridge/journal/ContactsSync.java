package dev.larkbridge.journal;

import android.Manifest;
import android.content.ContentProviderOperation;
import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Context;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.provider.ContactsContract.CommonDataKinds.Organization;
import android.provider.ContactsContract.CommonDataKinds.Phone;
import android.provider.ContactsContract.CommonDataKinds.StructuredName;
import android.provider.ContactsContract.Data;
import android.provider.ContactsContract.RawContacts;

import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeSet;

/**
 * Keeps the phone's contacts "NN Label" = (area) 555-01NN in step with the command map, in the
 * phone's Google account so they sync to Google Contacts (and the car's phone book). Never deletes:
 * a number with no command keeps (or gets nothing new beyond) "NN Unassigned". Background thread.
 */
final class ContactsSync {
    static final class SyncReport {
        final boolean hasPermission;
        final boolean hasGoogleAccount;
        final int totalExisting;
        final Set<Integer> toCreate;
        final Set<Integer> toRename;
        final Set<Integer> readyUnassignedSlots;
        final Map<Integer, String> existingNames;

        SyncReport(boolean hasPermission, boolean hasGoogleAccount, int totalExisting,
                Set<Integer> toCreate, Set<Integer> toRename, Set<Integer> readyUnassignedSlots,
                Map<Integer, String> existingNames) {
            this.hasPermission = hasPermission;
            this.hasGoogleAccount = hasGoogleAccount;
            this.totalExisting = totalExisting;
            this.toCreate = Collections.unmodifiableSet(toCreate);
            this.toRename = Collections.unmodifiableSet(toRename);
            this.readyUnassignedSlots = Collections.unmodifiableSet(readyUnassignedSlots);
            this.existingNames = Collections.unmodifiableMap(existingNames);
        }

        int pendingCount() { return toCreate.size() + toRename.size(); }
        boolean inSync() { return hasPermission && pendingCount() == 0; }
        boolean needsSync(int slot) { return toCreate.contains(slot) || toRename.contains(slot); }
    }

    private ContactsSync() {}

    /** Read-only diff between CommandMap and the phone's 555-01NN contacts. Background thread. */
    static SyncReport inspect(Context ctx) {
        if (ctx.checkSelfPermission(Manifest.permission.READ_CONTACTS) != PackageManager.PERMISSION_GRANTED) {
            return new SyncReport(false, false, 0, Collections.emptySet(), Collections.emptySet(),
                    Collections.emptySet(), Collections.emptyMap());
        }
        ContentResolver cr = ctx.getContentResolver();
        String account = null;
        try (Cursor c = cr.query(RawContacts.CONTENT_URI, new String[] {RawContacts.ACCOUNT_NAME},
                RawContacts.ACCOUNT_TYPE + "='com.google' AND " + RawContacts.DELETED + "=0", null, null)) {
            if (c != null && c.moveToFirst()) account = c.getString(0);
        }

        Map<Integer, List<Long>> existing = findExisting(cr);
        Map<Integer, String> existingNames = new HashMap<>();
        Set<Integer> mixedNames = new TreeSet<>();
        for (Map.Entry<Integer, List<Long>> e : existing.entrySet()) {
            String first = null;
            for (long raw : e.getValue()) {
                String cur = currentName(cr, raw);
                cur = cur == null ? "" : cur;
                if (first == null) first = cur;
                else if (!first.equals(cur)) mixedNames.add(e.getKey());
            }
            existingNames.put(e.getKey(), first == null ? "" : first);
        }

        List<CommandMap.Cmd> cmds = CommandMap.load(ctx);
        Map<Integer, String> wanted = new HashMap<>();
        for (CommandMap.Cmd c : cmds) wanted.put(c.n, CommandMap.two(c.n) + " " + c.label);

        Set<Integer> toCreate = new TreeSet<>();
        Set<Integer> toRename = new TreeSet<>();
        Set<Integer> readyUnassigned = new TreeSet<>();

        for (Map.Entry<Integer, String> w : wanted.entrySet()) {
            int n = w.getKey();
            if (!existing.containsKey(n)) {
                toCreate.add(n);
            } else if (!w.getValue().equals(existingNames.get(n)) || mixedNames.contains(n)) {
                toRename.add(n);
            }
        }
        for (int n : existing.keySet()) {
            if (!wanted.containsKey(n)) {
                if (!CommandMap.isFixed(n)) readyUnassigned.add(n);
                String expected = CommandMap.two(n) + " Unassigned";
                if (!expected.equals(existingNames.get(n)) || mixedNames.contains(n)) toRename.add(n);
            }
        }
        return new SyncReport(true, account != null, existing.size(), toCreate, toRename,
                readyUnassigned, existingNames);
    }

    /** Number -> every raw contact that carries it (a contact made on two phones of one Google
     *  account syncs back as two raw contacts; each must be renamed, or one keeps a stale name). */
    private static Map<Integer, List<Long>> findExisting(ContentResolver cr) {
        Map<Integer, List<Long>> existing = new HashMap<>();
        try (Cursor c = cr.query(Data.CONTENT_URI, new String[] {Data.RAW_CONTACT_ID, Phone.NUMBER},
                Data.MIMETYPE + "=?", new String[] {Phone.CONTENT_ITEM_TYPE}, null)) {
            while (c != null && c.moveToNext()) {
                String digits = String.valueOf(c.getString(1)).replaceAll("[^0-9]", "");
                if (digits.length() == 11 && digits.startsWith("1")) digits = digits.substring(1);
                String local = digits.length() == 10 ? digits.substring(3) : digits;
                if (local.length() == 7 && local.startsWith("55501")) {
                    List<Long> raws = existing.computeIfAbsent(Integer.parseInt(local.substring(5)),
                            k -> new ArrayList<>());
                    if (!raws.contains(c.getLong(0))) raws.add(c.getLong(0));
                }
            }
        }
        return existing;
    }

    static String run(Context ctx) {
        ContentResolver cr = ctx.getContentResolver();
        String area = CommandMap.areaCode(ctx);

        /* The Google account: the one other contacts on the phone already use. */
        String account = null;
        try (Cursor c = cr.query(RawContacts.CONTENT_URI, new String[] {RawContacts.ACCOUNT_NAME},
                RawContacts.ACCOUNT_TYPE + "='com.google' AND " + RawContacts.DELETED + "=0", null, null)) {
            if (c != null && c.moveToFirst()) account = c.getString(0);
        }

        /* Existing 555-01NN contacts: number -> raw contact id. */
        Map<Integer, List<Long>> existing = findExisting(cr);

        int created = 0, renamed = 0;
        ArrayList<ContentProviderOperation> ops = new ArrayList<>();
        List<CommandMap.Cmd> cmds = CommandMap.load(ctx);
        Map<Integer, String> wanted = new HashMap<>();
        for (CommandMap.Cmd c : cmds) wanted.put(c.n, CommandMap.two(c.n) + " " + c.label);
        for (int n : existing.keySet()) {
            if (!wanted.containsKey(n)) wanted.put(n, CommandMap.two(n) + " Unassigned");
        }
        for (Map.Entry<Integer, String> w : wanted.entrySet()) {
            int n = w.getKey();
            String name = w.getValue();
            List<Long> raws = existing.get(n);
            if (raws == null) {
                int back = ops.size();
                ops.add(ContentProviderOperation.newInsert(RawContacts.CONTENT_URI)
                        .withValue(RawContacts.ACCOUNT_TYPE, account == null ? null : "com.google")
                        .withValue(RawContacts.ACCOUNT_NAME, account).build());
                ops.add(ContentProviderOperation.newInsert(Data.CONTENT_URI)
                        .withValueBackReference(Data.RAW_CONTACT_ID, back)
                        .withValue(Data.MIMETYPE, StructuredName.CONTENT_ITEM_TYPE)
                        .withValue(StructuredName.DISPLAY_NAME, name)
                        .withValue(StructuredName.GIVEN_NAME, name).build());
                ops.add(ContentProviderOperation.newInsert(Data.CONTENT_URI)
                        .withValueBackReference(Data.RAW_CONTACT_ID, back)
                        .withValue(Data.MIMETYPE, Phone.CONTENT_ITEM_TYPE)
                        .withValue(Phone.NUMBER, "(" + area + ") 555-01" + CommandMap.two(n))
                        .withValue(Phone.TYPE, Phone.TYPE_MOBILE).build());
                ops.add(ContentProviderOperation.newInsert(Data.CONTENT_URI)
                        .withValueBackReference(Data.RAW_CONTACT_ID, back)
                        .withValue(Data.MIMETYPE, Organization.CONTENT_ITEM_TYPE)
                        .withValue(Organization.COMPANY, CommandMap.CONTACT_ORG).build());
                created++;
            } else {
                for (long raw : raws) {
                    if (name.equals(currentName(cr, raw))) continue;
                    ContentValues v = new ContentValues();
                    v.put(StructuredName.DISPLAY_NAME, name);
                    v.put(StructuredName.GIVEN_NAME, name);
                    v.putNull(StructuredName.FAMILY_NAME);
                    v.putNull(StructuredName.MIDDLE_NAME);
                    int rows = cr.update(Data.CONTENT_URI, v, Data.RAW_CONTACT_ID + "=? AND " + Data.MIMETYPE + "=?",
                            new String[] {String.valueOf(raw), StructuredName.CONTENT_ITEM_TYPE});
                    if (rows == 0) {
                        ops.add(ContentProviderOperation.newInsert(Data.CONTENT_URI)
                                .withValue(Data.RAW_CONTACT_ID, raw)
                                .withValue(Data.MIMETYPE, StructuredName.CONTENT_ITEM_TYPE)
                                .withValue(StructuredName.DISPLAY_NAME, name)
                                .withValue(StructuredName.GIVEN_NAME, name).build());
                    }
                    renamed++;
                }
            }
        }
        try {
            if (!ops.isEmpty()) cr.applyBatch("com.android.contacts", ops);
        } catch (Exception e) {
            J.log("contacts_sync_failed", "error", e.toString());
            return "Contact sync failed: " + e.getMessage();
        }
        J.log("contacts_synced", "created", created, "renamed", renamed, "google", account != null);
        return "Contacts: " + created + " added, " + renamed + " renamed"
                + (account == null ? " (no Google account found: saved on the phone only)" : "");
    }

    private static String currentName(ContentResolver cr, long raw) {
        try (Cursor c = cr.query(Data.CONTENT_URI, new String[] {StructuredName.DISPLAY_NAME},
                Data.RAW_CONTACT_ID + "=? AND " + Data.MIMETYPE + "=?",
                new String[] {String.valueOf(raw), StructuredName.CONTENT_ITEM_TYPE}, null)) {
            return c != null && c.moveToFirst() ? c.getString(0) : null;
        }
    }
}
