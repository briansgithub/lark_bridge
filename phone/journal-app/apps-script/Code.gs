/**
 * LarkBridge voice journal: append-only Google Doc sink.
 *
 * Setup (once):
 *   1. script.google.com -> New project -> paste this file.
 *   2. Project Settings -> Script Properties -> add TOKEN = the token copied from the phone app.
 *   3. Deploy -> New deployment -> Web app; Execute as: Me; Who has access: Anyone.
 *   4. Paste the .../exec URL into the phone app and tap Save URL.
 * The first entry creates the Doc "LarkBridge Journal" in your Drive (its id is stored as DOC_ID);
 * set DOC_ID yourself to use an existing Doc instead.
 *
 * Request: POST JSON {token, entry: {id, ts, text, ...}}. Reply: {ok: true, doc: <doc id>} or
 * {ok: false, error}. Ids already appended are acknowledged without appending again, so phone
 * retries never duplicate a line.
 */
function doPost(e) {
  var lock = LockService.getScriptLock();
  lock.waitLock(20000);
  try {
    var props = PropertiesService.getScriptProperties();
    var token = props.getProperty('TOKEN');
    var body = JSON.parse((e && e.postData && e.postData.contents) || '{}');
    if (!token || body.token !== token) return reply({ok: false, error: 'bad token'});
    var entry = body.entry || {};
    var id = String(entry.id || '');
    var text = String(entry.text || '').trim();
    if (!id || !text) return reply({ok: false, error: 'missing id or text'});

    var doc = openDoc(props);
    var seen = JSON.parse(props.getProperty('SEEN') || '[]');
    var duplicate = seen.indexOf(id) >= 0;
    if (!duplicate) {
      doc.getBody().appendParagraph(String(entry.ts || id) + ' — ' + text);
      doc.saveAndClose();
      seen.push(id);
      if (seen.length > 500) seen = seen.slice(seen.length - 500);
      props.setProperty('SEEN', JSON.stringify(seen));
    }
    return reply({ok: true, doc: doc.getId(), duplicate: duplicate});
  } catch (err) {
    return reply({ok: false, error: String(err)});
  } finally {
    lock.releaseLock();
  }
}

/** Opening the URL in a browser shows whether the script is deployed (no journal content). */
function doGet() {
  return reply({ok: true, service: 'LarkBridge journal'});
}

function openDoc(props) {
  var id = props.getProperty('DOC_ID');
  if (id) {
    try { return DocumentApp.openById(id); } catch (err) { /* deleted: make a new one */ }
  }
  var doc = DocumentApp.create('LarkBridge Journal');
  props.setProperty('DOC_ID', doc.getId());
  return doc;
}

function reply(obj) {
  return ContentService.createTextOutput(JSON.stringify(obj)).setMimeType(ContentService.MimeType.JSON);
}
