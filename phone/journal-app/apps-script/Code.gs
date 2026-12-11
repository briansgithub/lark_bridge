/**
 * LarkBridge voice journal: richly formatted, append-only Google Doc sink.
 *
 * Setup (once):
 *   1. script.google.com -> New project -> paste this file.
 *   2. Project Settings -> Script Properties:
 *        TOKEN           = the token copied from the phone app (required)
 *        DOC_ID          = existing Google Doc ID (optional; created on first entry if unset)
 *        ORDER           = "newest" (default, newest at top) or "oldest" (chronological)
 *        TIME_FORMAT     = "12h" (default, e.g. 2:41 PM) or "24h" (e.g. 14:41)
 *        GEMINI_API_KEY  = Google AI Studio API key (optional; enables AI cleanup, titles & TODOs)
 *        GEMINI_MODEL    = Gemini model name (optional; default "gemini-2.5-flash")
 *        KEEP_RAW        = "true" to tuck the original raw transcript below AI-cleaned text
 *   3. Deploy -> New deployment (or Manage deployments -> Edit -> New version) -> Web app;
 *      Execute as: Me; Who has access: Anyone.
 *   4. Paste the .../exec URL into the phone app and tap Save.
 *
 * Request: POST JSON {token, entry: {id, ts, text, seconds, ...}}.
 * Reply:   {ok: true, doc: <doc id>, duplicate: <bool>, ai: <bool>} or {ok: false, error}.
 * Ids already written are acknowledged without duplicating a note.
 */

const STYLE = {
  FONT: 'Roboto',
  MONTH_COLOR: '#1F1F1F',
  DAY_COLOR: '#1A73E8',
  TIME_COLOR: '#1A73E8',
  META_COLOR: '#5F6368',
  TITLE_COLOR: '#202124',
  BODY_COLOR: '#202124',
  TODO_BADGE_COLOR: '#C5221F',
  TODO_ITEM_COLOR: '#1F1F1F',
  ERROR_COLOR: '#B3261E',
  RAW_COLOR: '#80868B',
};

const MONTHS = [
  'January', 'February', 'March', 'April', 'May', 'June',
  'July', 'August', 'September', 'October', 'November', 'December',
];
const MONTHS_SHORT = [
  'Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun',
  'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec',
];
const WEEKDAYS = [
  'Sunday', 'Monday', 'Tuesday', 'Wednesday', 'Thursday', 'Friday', 'Saturday',
];

function doPost(e) {
  const lock = LockService.getScriptLock();
  lock.waitLock(25000);
  try {
    const props = PropertiesService.getScriptProperties();
    const token = props.getProperty('TOKEN');
    const body = JSON.parse((e && e.postData && e.postData.contents) || '{}');
    if (!token || body.token !== token) return reply({ok: false, error: 'bad token'});

    const entry = body.entry || body;
    const id = String(entry.id || '').trim();
    const rawText = String(entry.text || '').trim();
    if (!id || !rawText) return reply({ok: false, error: 'missing id or text'});

    const doc = openDoc(props);
    const seen = JSON.parse(props.getProperty('SEEN') || '[]');
    const duplicate = seen.indexOf(id) >= 0;
    let aiUsed = false;

    if (!duplicate) {
      const cfg = loadConfig(props);
      const formatted = prepareEntry(entry, rawText, cfg);
      aiUsed = formatted.aiUsed;
      insertFormattedEntry(doc.getBody(), formatted, cfg);
      doc.saveAndClose();

      seen.push(id);
      if (seen.length > 500) seen.splice(0, seen.length - 500);
      props.setProperty('SEEN', JSON.stringify(seen));
    }

    return reply({ok: true, doc: doc.getId(), duplicate: duplicate, ai: aiUsed});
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

// ---------------------------------------------------------------- config & doc helpers

function loadConfig(props) {
  const order = String(props.getProperty('ORDER') || 'newest').trim().toLowerCase();
  const timeFormat = String(props.getProperty('TIME_FORMAT') || '12h').trim().toLowerCase();
  const geminiKey = String(props.getProperty('GEMINI_API_KEY') || '').trim();
  const geminiModel = String(props.getProperty('GEMINI_MODEL') || 'gemini-2.5-flash').trim();
  const keepRaw = String(props.getProperty('KEEP_RAW') || 'false').trim().toLowerCase() === 'true';
  return {
    newestFirst: order !== 'oldest',
    use24h: timeFormat === '24h',
    geminiKey: geminiKey,
    geminiModel: geminiModel || 'gemini-2.5-flash',
    keepRaw: keepRaw,
  };
}

function openDoc(props) {
  const id = props.getProperty('DOC_ID');
  if (id) {
    try {
      return DocumentApp.openById(id);
    } catch (err) {
      // Deleted or inaccessible: create a fresh Doc below.
    }
  }
  const doc = DocumentApp.create('LarkBridge Journal');
  props.setProperty('DOC_ID', doc.getId());
  return doc;
}

// ---------------------------------------------------------------- entry parsing & AI cleanup

function parseTimestamp(tsStr, fallbackId) {
  const src = String(tsStr || fallbackId || '').trim();
  // Matches "2026-12-11 14:05" or "20261211-140530"
  let m = src.match(/^(\d{4})-(\d{2})-(\d{2})[ T](\d{2}):(\d{2})/);
  if (!m) m = src.match(/^(\d{4})(\d{2})(\d{2})-(\d{2})(\d{2})/);
  if (!m) {
    const now = new Date();
    return buildDateMeta(now.getFullYear(), now.getMonth() + 1, now.getDate(),
      now.getHours(), now.getMinutes());
  }
  return buildDateMeta(
    parseInt(m[1], 10),
    parseInt(m[2], 10),
    parseInt(m[3], 10),
    parseInt(m[4], 10),
    parseInt(m[5], 10)
  );
}

function buildDateMeta(year, month, day, hour, minute) {
  const d = new Date(year, month - 1, day, hour, minute, 0);
  const pad2 = function(n) { return (n < 10 ? '0' : '') + n; };
  const h12 = (hour % 12) || 12;
  const ampm = hour < 12 ? 'AM' : 'PM';
  return {
    year: year,
    month: month,
    day: day,
    monthKey: year * 100 + month,
    dayKey: day,
    monthHeading: MONTHS[month - 1] + ' ' + year,
    dayHeading: WEEKDAYS[d.getDay()] + ', ' + MONTHS_SHORT[month - 1] + ' ' + day,
    time12: h12 + ':' + pad2(minute) + ' ' + ampm,
    time24: pad2(hour) + ':' + pad2(minute),
  };
}

function formatDuration(seconds) {
  const s = Math.round(Number(seconds) || 0);
  if (s <= 0) return '';
  if (s < 60) return s + 's';
  const m = Math.floor(s / 60);
  const rem = s % 60;
  return rem === 0 ? (m + 'm') : (m + 'm ' + rem + 's');
}

function capitalizeFirst(s) {
  const t = String(s || '').trim();
  if (!t) return '';
  return t.charAt(0).toUpperCase() + t.slice(1);
}

/** Splits spoken "new paragraph" cues into separate paragraphs, keeping sentence punctuation. */
function splitSpokenParagraphs(text) {
  const parts = String(text || '')
    .split(/(?:,?\s*\bnew paragraph\b\s*[,:.\-–—]*\s*)/i)
    .map(function(p) { return capitalizeFirst(p); })
    .filter(function(p) { return p.length > 0; });
  return parts.length > 0 ? parts : [String(text || '').trim()];
}

function prepareEntry(entry, rawText, cfg) {
  const dateMeta = parseTimestamp(entry.ts, entry.id);
  const duration = formatDuration(entry.seconds);
  const isError = /^\((?:not transcribed|no words heard)/i.test(rawText);

  let isTodo = false;
  let workingText = rawText;

  if (!isError) {
    const todoRe = /^(?:to[\s-]?do|reminder|note to self|remind me(?:\s+to)?)\b[\s:,\-–—]*/i;
    if (todoRe.test(workingText)) {
      isTodo = true;
      const stripped = workingText.replace(todoRe, '').trim();
      if (stripped) workingText = capitalizeFirst(stripped);
    }
  }

  let title = '';
  let paragraphs = isError ? [rawText] : splitSpokenParagraphs(workingText);
  let todos = [];
  let aiUsed = false;

  if (!isError && cfg.geminiKey && workingText.split(/\s+/).length >= 4) {
    const ai = polishWithGemini(workingText, isTodo, cfg);
    if (ai) {
      aiUsed = true;
      title = ai.title || '';
      if (ai.paragraphs && ai.paragraphs.length > 0) paragraphs = ai.paragraphs;
      if (ai.todos && ai.todos.length > 0) todos = ai.todos;
      if (ai.isTodo) isTodo = true;
    }
  }

  return {
    monthKey: dateMeta.monthKey,
    dayKey: dateMeta.dayKey,
    monthHeading: dateMeta.monthHeading,
    dayHeading: dateMeta.dayHeading,
    timeLabel: cfg.use24h ? dateMeta.time24 : dateMeta.time12,
    duration: duration,
    isError: isError,
    isTodo: isTodo,
    title: title,
    paragraphs: paragraphs,
    todos: todos,
    rawText: rawText,
    aiUsed: aiUsed,
  };
}

/**
 * Optional Gemini API pass: fixes speech-to-text quirks, adds paragraph breaks, a short title,
 * and extracts action items without altering the speaker's meaning. Never throws.
 */
function polishWithGemini(text, alreadyTodo, cfg) {
  try {
    const url = 'https://generativelanguage.googleapis.com/v1beta/models/'
      + encodeURIComponent(cfg.geminiModel)
      + ':generateContent?key=' + encodeURIComponent(cfg.geminiKey);

    const prompt =
      'Clean up this car voice-journal transcript lightly without changing the speaker\'s meaning or tone. '
      + 'Fix obvious speech-to-text typos, capitalization, and punctuation; split into multiple paragraphs '
      + 'only if there are distinct thoughts (or spoken "new paragraph" cues). '
      + 'Return JSON with fields:\n'
      + '- "title": concise 2-5 word summary title (empty string if the note is a single short sentence)\n'
      + '- "paragraphs": array of cleaned paragraph strings\n'
      + '- "isTodo": boolean (true if the whole note is a task/reminder)\n'
      + '- "todos": array of short concrete action items extracted only if the note explicitly mentions tasks to do (else [])\n\n'
      + 'Transcript:\n' + text;

    const payload = {
      contents: [{parts: [{text: prompt}]}],
      generationConfig: {
        temperature: 0.2,
        responseMimeType: 'application/json',
      },
    };

    const resp = UrlFetchApp.fetch(url, {
      method: 'post',
      contentType: 'application/json',
      payload: JSON.stringify(payload),
      muteHttpExceptions: true,
    });
    if (resp.getResponseCode() !== 200) return null;

    const data = JSON.parse(resp.getContentText());
    const rawJson = data && data.candidates && data.candidates[0]
      && data.candidates[0].content && data.candidates[0].content.parts
      && data.candidates[0].content.parts[0] && data.candidates[0].content.parts[0].text;
    if (!rawJson) return null;

    const parsed = JSON.parse(rawJson);
    const paragraphs = Array.isArray(parsed.paragraphs)
      ? parsed.paragraphs.map(function(s) { return String(s || '').trim(); }).filter(Boolean)
      : [];
    if (paragraphs.length === 0) return null;

    const todos = Array.isArray(parsed.todos)
      ? parsed.todos.map(function(s) { return String(s || '').trim(); }).filter(Boolean)
      : [];
    const title = typeof parsed.title === 'string' ? parsed.title.trim() : '';
    const isTodo = Boolean(parsed.isTodo || alreadyTodo);

    // Avoid duplicating a single-item TODO both as body and as a checkbox underneath.
    const cleanTodos = (isTodo && paragraphs.length === 1 && todos.length === 1) ? [] : todos;
    return {title: title, paragraphs: paragraphs, todos: cleanTodos, isTodo: isTodo};
  } catch (err) {
    return null;
  }
}

// ---------------------------------------------------------------- Google Docs rich layout

function insertFormattedEntry(body, item, cfg) {
  // Clean up the single empty starter paragraph on a brand-new Doc.
  if (body.getNumChildren() === 1) {
    const first = body.getChild(0);
    if (first.getType() === DocumentApp.ElementType.PARAGRAPH && first.asParagraph().getText().trim() === '') {
      // Keep it until after we insert at index 0, then remove it below (Docs forbids 0 children).
      const insertAt = ensureDateHeadings(body, item, cfg.newestFirst);
      writeEntryBlocks(body, insertAt, item, cfg);
      const last = body.getChild(body.getNumChildren() - 1);
      if (last.getType() === DocumentApp.ElementType.PARAGRAPH && last.asParagraph().getText().trim() === '') {
        body.removeChild(last);
      }
      return;
    }
  }

  const insertAt = ensureDateHeadings(body, item, cfg.newestFirst);
  writeEntryBlocks(body, insertAt, item, cfg);
}

function parseMonthHeadingKey(text) {
  const m = String(text || '').trim().match(/^([A-Za-z]+)\s+(\d{4})$/);
  if (!m) return -1;
  const idx = MONTHS.indexOf(m[1]);
  return idx < 0 ? -1 : parseInt(m[2], 10) * 100 + (idx + 1);
}

function parseDayHeadingKey(text) {
  const m = String(text || '').trim().match(/^[A-Za-z]+,\s+[A-Za-z]+\s+(\d{1,2})$/);
  return m ? parseInt(m[1], 10) : -1;
}

/**
 * Ensures Month (Heading 1) and Day (Heading 2) exist in chronological or reverse-chronological
 * order (even when offline-queued entries arrive out of order), and returns the child index where
 * the new entry should be inserted.
 */
function ensureDateHeadings(body, item, newestFirst) {
  const monthTitle = item.monthHeading;
  const dayTitle = item.dayHeading;

  let monthIdx = findHeadingIndex(body, DocumentApp.ParagraphHeading.HEADING1, monthTitle, 0, body.getNumChildren());
  if (monthIdx < 0) {
    monthIdx = findHeadingInsertIndex(body, DocumentApp.ParagraphHeading.HEADING1,
      0, body.getNumChildren(), item.monthKey, parseMonthHeadingKey, newestFirst);
    const mp = body.insertParagraph(monthIdx, monthTitle);
    styleMonthHeading(mp);
  }

  const monthEnd = findNextHeadingAtOrAbove(body, monthIdx + 1, 1);
  let dayIdx = findHeadingIndex(body, DocumentApp.ParagraphHeading.HEADING2, dayTitle, monthIdx + 1, monthEnd);
  if (dayIdx < 0) {
    dayIdx = findHeadingInsertIndex(body, DocumentApp.ParagraphHeading.HEADING2,
      monthIdx + 1, monthEnd, item.dayKey, parseDayHeadingKey, newestFirst);
    const dp = body.insertParagraph(dayIdx, dayTitle);
    styleDayHeading(dp);
  }

  if (newestFirst) {
    return dayIdx + 1;
  }
  return findNextHeadingAtOrAbove(body, dayIdx + 1, 2);
}

function findHeadingInsertIndex(body, headingType, startIdx, endIdx, targetKey, keyFn, newestFirst) {
  let sawAny = false;
  for (let i = startIdx; i < endIdx; i++) {
    const child = body.getChild(i);
    if (child.getType() !== DocumentApp.ElementType.PARAGRAPH) continue;
    const p = child.asParagraph();
    if (p.getHeading() !== headingType) continue;
    sawAny = true;
    const k = keyFn(p.getText());
    if (k < 0) continue;
    if (newestFirst ? (targetKey > k) : (targetKey < k)) {
      return i;
    }
  }
  // If no headings exist yet (e.g. legacy plain paragraphs below), place newest at startIdx.
  return (!sawAny && newestFirst) ? startIdx : endIdx;
}

function findHeadingIndex(body, headingType, text, startIdx, endIdx) {
  for (let i = startIdx; i < endIdx; i++) {
    const child = body.getChild(i);
    if (child.getType() !== DocumentApp.ElementType.PARAGRAPH) continue;
    const p = child.asParagraph();
    if (p.getHeading() === headingType && p.getText().trim() === text) {
      return i;
    }
  }
  return -1;
}

/** Finds the next paragraph with Heading level <= maxLevel (1 = H1, 2 = H1 or H2), or body end. */
function findNextHeadingAtOrAbove(body, startIdx, maxLevel) {
  const count = body.getNumChildren();
  for (let i = startIdx; i < count; i++) {
    const child = body.getChild(i);
    if (child.getType() !== DocumentApp.ElementType.PARAGRAPH) continue;
    const h = child.asParagraph().getHeading();
    if (h === DocumentApp.ParagraphHeading.HEADING1) return i;
    if (maxLevel >= 2 && h === DocumentApp.ParagraphHeading.HEADING2) return i;
  }
  return count;
}

function styleMonthHeading(p) {
  p.setHeading(DocumentApp.ParagraphHeading.HEADING1);
  p.setSpacingBefore(18);
  p.setSpacingAfter(4);
  const t = p.editAsText();
  if (t.getText().length > 0) {
    t.setFontFamily(STYLE.FONT);
    t.setFontSize(16);
    t.setBold(true);
    t.setForegroundColor(STYLE.MONTH_COLOR);
  }
}

function styleDayHeading(p) {
  p.setHeading(DocumentApp.ParagraphHeading.HEADING2);
  p.setSpacingBefore(12);
  p.setSpacingAfter(6);
  const t = p.editAsText();
  if (t.getText().length > 0) {
    t.setFontFamily(STYLE.FONT);
    t.setFontSize(12.5);
    t.setBold(true);
    t.setForegroundColor(STYLE.DAY_COLOR);
  }
}

function writeEntryBlocks(body, startIdx, item, cfg) {
  let idx = startIdx;

  // 1. Metadata header line: "[TODO  ]11:46 AM · 59s[ — Short Title]"
  const headerSegments = [];
  if (item.isTodo) {
    headerSegments.push({text: 'TODO  ', bold: true, color: STYLE.TODO_BADGE_COLOR, size: 9.5});
  }
  headerSegments.push({text: item.timeLabel, bold: true, color: STYLE.TIME_COLOR, size: 10});
  if (item.duration) {
    headerSegments.push({text: ' · ' + item.duration, bold: false, color: STYLE.META_COLOR, size: 9.5});
  }
  if (item.title) {
    headerSegments.push({text: ' — ' + item.title, bold: true, color: STYLE.TITLE_COLOR, size: 10.5});
  }

  const headerFull = headerSegments.map(function(s) { return s.text; }).join('');
  const hp = body.insertParagraph(idx++, headerFull);
  hp.setHeading(DocumentApp.ParagraphHeading.NORMAL);
  hp.setSpacingBefore(8);
  hp.setSpacingAfter(2);
  hp.setLineSpacing(1.15);

  const ht = hp.editAsText();
  ht.setFontFamily(STYLE.FONT);
  let pos = 0;
  for (let i = 0; i < headerSegments.length; i++) {
    const seg = headerSegments[i];
    const end = pos + seg.text.length - 1;
    if (end >= pos) {
      ht.setBold(pos, end, seg.bold);
      ht.setForegroundColor(pos, end, seg.color);
      ht.setFontSize(pos, end, seg.size);
    }
    pos = end + 1;
  }

  // 2. Entry body paragraph(s)
  const hasTodosBelow = item.todos && item.todos.length > 0;
  const hasRawBelow = cfg.keepRaw && item.aiUsed;
  for (let i = 0; i < item.paragraphs.length; i++) {
    const isLastBody = (i === item.paragraphs.length - 1);
    const prefix = (item.isTodo && i === 0 && !hasTodosBelow) ? '☐ ' : '';
    const bp = body.insertParagraph(idx++, prefix + item.paragraphs[i]);
    bp.setHeading(DocumentApp.ParagraphHeading.NORMAL);
    bp.setSpacingBefore(0);
    bp.setSpacingAfter(isLastBody && !hasTodosBelow && !hasRawBelow ? 10 : 4);
    bp.setLineSpacing(1.25);

    const bt = bp.editAsText();
    if (bt.getText().length > 0) {
      bt.setFontFamily(STYLE.FONT);
      bt.setFontSize(11);
      bt.setBold(false);
      bt.setItalic(item.isError);
      bt.setForegroundColor(item.isError ? STYLE.ERROR_COLOR : STYLE.BODY_COLOR);
    }
  }

  // 3. Extracted action items (when Gemini AI finds tasks in a longer note)
  if (hasTodosBelow) {
    for (let i = 0; i < item.todos.length; i++) {
      const isLastTodo = (i === item.todos.length - 1);
      const tp = body.insertParagraph(idx++, '☐ ' + item.todos[i]);
      tp.setHeading(DocumentApp.ParagraphHeading.NORMAL);
      tp.setIndentStart(14);
      tp.setSpacingBefore(0);
      tp.setSpacingAfter(isLastTodo && !hasRawBelow ? 10 : 2);
      tp.setLineSpacing(1.2);
      const tt = tp.editAsText();
      if (tt.getText().length > 0) {
        tt.setFontFamily(STYLE.FONT);
        tt.setFontSize(10.5);
        tt.setBold(false);
        tt.setForegroundColor(STYLE.TODO_ITEM_COLOR);
      }
    }
  }

  // 4. Optional original raw transcript when KEEP_RAW=true and AI cleanup ran
  if (hasRawBelow) {
    const rp = body.insertParagraph(idx++, 'Raw: ' + item.rawText);
    rp.setHeading(DocumentApp.ParagraphHeading.NORMAL);
    rp.setSpacingBefore(2);
    rp.setSpacingAfter(10);
    rp.setLineSpacing(1.15);
    const rt = rp.editAsText();
    if (rt.getText().length > 0) {
      rt.setFontFamily(STYLE.FONT);
      rt.setFontSize(9);
      rt.setItalic(true);
      rt.setForegroundColor(STYLE.RAW_COLOR);
    }
  }
}

/**
 * Optional one-time migration helper (run manually from the Apps Script editor):
 * Converts existing plain "YYYY-MM-DD HH:MM — text" lines in your Doc into the styled format.
 */
function reformatLegacyEntries() {
  const props = PropertiesService.getScriptProperties();
  const cfg = loadConfig(props);
  // Don't burn Gemini calls during a bulk legacy reformat unless you specifically want to.
  const localCfg = {
    newestFirst: cfg.newestFirst,
    use24h: cfg.use24h,
    geminiKey: '',
    geminiModel: cfg.geminiModel,
    keepRaw: false,
  };
  const doc = openDoc(props);
  const body = doc.getBody();
  const legacyRe = /^(\d{4}-\d{2}-\d{2}\s+\d{2}:\d{2})\s+[—–-]\s+(.+)$/;

  const found = [];
  for (let i = 0; i < body.getNumChildren(); i++) {
    const child = body.getChild(i);
    if (child.getType() !== DocumentApp.ElementType.PARAGRAPH) continue;
    const p = child.asParagraph();
    if (p.getHeading() !== DocumentApp.ParagraphHeading.NORMAL) continue;
    const m = p.getText().trim().match(legacyRe);
    if (m) found.push({para: p, ts: m[1], text: m[2]});
  }
  if (found.length === 0) return;

  // Insert a temporary sentinel if removing all paragraphs would empty the Doc.
  const sentinel = body.appendParagraph('');
  for (let i = 0; i < found.length; i++) {
    body.removeChild(found[i].para);
  }
  for (let i = 0; i < found.length; i++) {
    const item = prepareEntry({id: 'legacy-' + i, ts: found[i].ts}, found[i].text, localCfg);
    insertFormattedEntry(body, item, localCfg);
  }
  if (body.getNumChildren() > 1) {
    try { body.removeChild(sentinel); } catch (ignored) {}
  }
  doc.saveAndClose();
}

function reply(obj) {
  return ContentService.createTextOutput(JSON.stringify(obj))
    .setMimeType(ContentService.MimeType.JSON);
}
