const state = {
  ws: null,
  username: "",
  token: "",
  userId: null,
  connectedUsers: 0,
  docName: "",
  docId: null,
  version: null,
  lastServerContent: "",
  pendingRetry: "",
  collaboratorSet: new Set(),
  autoSyncTimer: null,
  lastSyncContent: "",
  errorDismissTimer: null,
  appliedOpIds: new Set(),
  receivedContentHashes: new Set(),
};

const els = {
  username: document.getElementById("username"),
  password: document.getElementById("password"),
  loginBtn: document.getElementById("loginBtn"),
  registerBtn: document.getElementById("registerBtn"),
  disconnectAuthBtn: document.getElementById("disconnectAuthBtn"),
  authStatus: document.getElementById("authStatus"),
  authContent: document.getElementById("authContent"),
  authLoggedin: document.getElementById("authLoggedin"),
  currentUsername: document.getElementById("currentUsername"),

  docControls: document.getElementById("docControls"),
  docTitle: document.getElementById("docTitle"),
  connectBtn: document.getElementById("connectBtn"),
  docStatus: document.getElementById("docStatus"),

  currentDocPanel: document.getElementById("currentDocPanel"),
  currentDocTitle: document.getElementById("currentDocTitle"),
  currentDocId: document.getElementById("currentDocId"),
  sidebarVersion: document.getElementById("sidebarVersion"),

  collaboratorsPanel: document.getElementById("collaboratorsPanel"),
  userCount: document.getElementById("userCount"),
  userList: document.getElementById("userList"),

  activityPanel: document.getElementById("activityPanel"),
  activityList: document.getElementById("activityList"),

  docInfoBar: document.getElementById("docInfoBar"),
  barDocTitle: document.getElementById("barDocTitle"),
  barDocId: document.getElementById("barDocId"),
  statusBadge: document.getElementById("statusBadge"),

  syncStatus: document.getElementById("syncStatus"),
  syncStatusText: document.getElementById("syncStatusText"),

  conflictBanner: document.getElementById("conflictBanner"),
  reloadServerBtn: document.getElementById("reloadServerBtn"),
  retryEditBtn: document.getElementById("retryEditBtn"),
  compareBtn: document.getElementById("compareBtn"),

  errorBanner: document.getElementById("errorBanner"),
  errorMessage: document.getElementById("errorMessage"),
  closeErrorBtn: document.getElementById("closeErrorBtn"),

  reconnectingBanner: document.getElementById("reconnectingBanner"),

  placeholderState: document.getElementById("placeholderState"),
  editorContainer: document.getElementById("editorContainer"),
  editor: document.getElementById("editor"),

  statusBar: document.getElementById("statusBar"),
  barVersion: document.getElementById("barVersion"),
  barPresence: document.getElementById("barPresence"),
  barLastEvent: document.getElementById("barLastEvent"),
  barSyncState: document.getElementById("barSyncState"),
};

let cmEditor = null;

function modeFromLanguage(lang) {
  const map = {
    plaintext: "text/plain",
    javascript: "javascript",
    python: "python",
    java: "text/x-java",
    cpp: "text/x-c++src",
    c: "text/x-csrc",
    sql: "text/x-sql",
    html: "htmlmixed",
    css: "css",
  };
  return map[lang] || "text/plain";
}

function initEditor() {
  if (window.CodeMirror && els.editor) {
    cmEditor = window.CodeMirror.fromTextArea(els.editor, {
      lineNumbers: true,
      mode: modeFromLanguage("plaintext"),
      theme: "material-darker",
      indentUnit: 2,
      tabSize: 2,
      lineWrapping: false,
      viewportMargin: Infinity,
    });
    
    cmEditor.on("change", () => {
      scheduleAutoSync();
    });
  } else {
    els.editor.addEventListener("input", () => {
      scheduleAutoSync();
    });
  }
}

function scheduleAutoSync() {
  if (!Number.isInteger(state.docId) || !Number.isInteger(state.version)) {
    return;
  }
  
  if (state.autoSyncTimer) {
    clearTimeout(state.autoSyncTimer);
  }
  
  state.autoSyncTimer = setTimeout(() => {
    autoSync();
  }, 500);
}

// ========== OPERATION DETECTION & EDGE CASE HANDLING ==========

function hashString(s) {
  let hash = 0;
  for (let i = 0; i < s.length; i++) {
    const char = s.charCodeAt(i);
    hash = ((hash << 5) - hash) + char;
    hash = hash & hash;
  }
  return Math.abs(hash).toString(36);
}

function detectOperation(oldContent, newContent) {
  if (oldContent === newContent) return null;
  
  if (!oldContent || !newContent) {
    if (!oldContent && newContent) {
      return {
        type: "INSERT",
        pos: 0,
        content: newContent,
        delCount: 0,
        description: `Inserted ${newContent.length} chars`
      };
    }
    if (oldContent && !newContent) {
      return {
        type: "DELETE",
        pos: 0,
        delCount: oldContent.length,
        description: `Deleted ${oldContent.length} chars`
      };
    }
  }

  let minPos = 0;
  while (minPos < oldContent.length && 
         minPos < newContent.length && 
         oldContent[minPos] === newContent[minPos]) {
    minPos++;
  }

  let oldLen = oldContent.length;
  let newLen = newContent.length;
  let maxLen = Math.min(oldLen, newLen) - minPos;
  let suffixLen = 0;
  while (suffixLen < maxLen &&
         oldContent[oldLen - 1 - suffixLen] === newContent[newLen - 1 - suffixLen]) {
    suffixLen++;
  }

  const deletedCount = oldLen - minPos - suffixLen;
  const insertedText = newContent.substring(minPos, newLen - suffixLen);
  const insertedCount = insertedText.length;

  if (deletedCount === 0 && insertedCount > 0) {
    const desc = insertedText.length > 40 ? 
      `Inserted "${insertedText.substring(0, 40)}..."` :
      `Inserted "${insertedText}"`;
    return {
      type: "INSERT",
      pos: minPos,
      content: insertedText,
      delCount: 0,
      description: `${desc} at pos ${minPos}`
    };
  }

  if (deletedCount > 0 && insertedCount === 0) {
    return {
      type: "DELETE",
      pos: minPos,
      delCount: deletedCount,
      description: `Deleted ${deletedCount} chars at pos ${minPos}`
    };
  }

  if (deletedCount > 0 && insertedCount > 0) {
    return {
      type: "REPLACE",
      pos: minPos,
      delCount: deletedCount,
      content: insertedText,
      description: `Replaced ${deletedCount} chars with "${insertedText.substring(0, 20)}..." at pos ${minPos}`
    };
  }

  return {
    type: "REPLACE",
    pos: 0,
    delCount: oldContent.length,
    content: newContent,
    description: "Full document replace"
  };
}

function applyOpToContent(content, op) {
  if (!op) return content;
  
  let result = content;
  
  if (op.type === "INSERT") {
    const before = content.substring(0, op.pos);
    const after = content.substring(op.pos);
    result = before + op.content + after;
  } else if (op.type === "DELETE") {
    const before = content.substring(0, op.pos);
    const safeDelCount = Math.min(op.delCount, content.length - op.pos);
    const after = content.substring(op.pos + safeDelCount);
    result = before + after;
  } else if (op.type === "REPLACE") {
    const before = content.substring(0, op.pos);
    const safeDelCount = Math.min(op.delCount, content.length - op.pos);
    const after = content.substring(op.pos + safeDelCount);
    result = before + op.content + after;
  }
  
  return result;
}

function normalizeOperation(op) {
  if (!op) {
    return null;
  }

  const normalized = {
    type: op.type,
    pos: Number.isInteger(op.pos) ? op.pos : 0,
    delCount: Number.isInteger(op.delCount) ? op.delCount : 0,
    content: op.content || "",
    description: op.description || "",
  };

  if (normalized.pos < 0) {
    normalized.pos = 0;
  }

  if (normalized.type === "INSERT") {
    if (normalized.content.length === 0) {
      return null;
    }
    normalized.delCount = 0;
    return normalized;
  }

  if (normalized.type === "DELETE") {
    if (normalized.delCount <= 0) {
      return null;
    }
    normalized.content = "";
    return normalized;
  }

  if (normalized.type === "REPLACE") {
    if (normalized.delCount <= 0 && normalized.content.length === 0) {
      return null;
    }
    if (normalized.delCount <= 0) {
      normalized.type = "INSERT";
      normalized.delCount = 0;
      return normalized;
    }
    if (normalized.content.length === 0) {
      normalized.type = "DELETE";
      return normalized;
    }
    return normalized;
  }

  return null;
}

function transformLocalOpAgainstRemote(localOp, remoteOp) {
  const local = normalizeOperation(localOp);
  const remote = normalizeOperation(remoteOp);
  if (!local || !remote) {
    return local;
  }

  const remoteInsertLen = remote.type === "INSERT" || remote.type === "REPLACE" ? remote.content.length : 0;
  const remoteDeleteLen = remote.type === "DELETE" || remote.type === "REPLACE" ? remote.delCount : 0;
  const remoteStart = remote.pos;
  const remoteEnd = remote.pos + remoteDeleteLen;

  if (remoteDeleteLen > 0) {
    if (local.pos > remoteStart) {
      const shift = Math.min(remoteDeleteLen, local.pos - remoteStart);
      local.pos -= shift;
    }

    if ((local.type === "DELETE" || local.type === "REPLACE") && local.delCount > 0) {
      const localStart = local.pos;
      const localEnd = local.pos + local.delCount;
      const overlapStart = Math.max(localStart, remoteStart);
      const overlapEnd = Math.min(localEnd, remoteEnd);
      if (overlapEnd > overlapStart) {
        local.delCount -= (overlapEnd - overlapStart);
      }
    }
  }

  if (remoteInsertLen > 0) {
    // Deterministic same-position rule: server-accepted insert takes precedence,
    // so the conflicting local insert is placed after it.
    if (local.type === "INSERT") {
      if (remoteStart < local.pos || remoteStart === local.pos) {
        local.pos += remoteInsertLen;
      }
    } else if (local.type === "DELETE" || local.type === "REPLACE") {
      if (remoteStart <= local.pos) {
        local.pos += remoteInsertLen;
      }
      // For inserts inside a local delete/replace span, keep the remote inserted text.
      // The remaining local delete still applies to the original base characters.
    }
  }

  return normalizeOperation(local);
}

function sendMergedRetry(version, mergedContent) {
  if (!Number.isInteger(state.docId) || !Number.isInteger(version)) {
    return;
  }

  state.pendingRetry = mergedContent;
  state.lastSyncContent = mergedContent;
  wsSend(`EDIT|${state.docId}|${version}|${mergedContent.length}|${mergedContent}`);
}

function handleVersionConflict(version, serverContent) {
  const localContent = editorGetValue();
  
  if (localContent === serverContent) {
    state.version = version;
    state.lastServerContent = serverContent;
    setSync(`Synced to version ${version}`, "idle");
    return;
  }
  
  const baseContent = state.lastServerContent;
  const localOp = detectOperation(baseContent, localContent);
  const remoteOp = detectOperation(baseContent, serverContent);
  
  if (!localOp) {
    state.version = version;
    state.lastServerContent = serverContent;
    state.lastSyncContent = serverContent;
    editorSetValue(serverContent);
    setSync(`Conflict resolved: using server version ${version}`, "idle");
    addActivity(`Accepted server version ${version} (no local changes)`, "event-sync");
    return;
  }

  try {
    const transformedLocal = transformLocalOpAgainstRemote(localOp, remoteOp) || localOp;
    const reapplied = applyOpToContent(serverContent, transformedLocal);
    state.version = version;
    state.lastServerContent = serverContent;
    state.lastSyncContent = serverContent;
    editorSetValue(reapplied);
    sendMergedRetry(version, reapplied);
    setSync(`Conflict merged: retrying local ${transformedLocal.type} on server v${version}`, "syncing");
    addActivity(`Smart merge+retry: ${transformedLocal.description || localOp.description} on server version ${version}`, "event-sync");
    return;
  } catch (e) {
    console.error("Failed to re-apply operation during conflict:", e);
  }

  els.conflictBanner.style.display = "block";
  setSync("Conflict: unable to merge, choose action", "conflict");
  addActivity("Unresolvable conflict - manual action required", "event-conflict");
}

// ========== END OPERATION DETECTION & EDGE CASE HANDLING ==========

function autoSync() {
  if (!Number.isInteger(state.docId) || !Number.isInteger(state.version)) {
    return;
  }
  
  const content = editorGetValue();
  if (content === state.lastSyncContent) {
    return;
  }

  const op = detectOperation(state.lastSyncContent, content);
  if (!op) {
    return;
  }

  state.lastSyncContent = content;
  state.pendingRetry = content;
  
  const opDesc = op.description || "Edit";
  setSync(`Syncing: ${opDesc}`, "syncing");
  
  addActivity(`Syncing: ${opDesc}`, "event-sync");
  
  wsSend(`EDIT|${state.docId}|${state.version}|${content.length}|${content}`);
}

function editorGetValue() {
  if (cmEditor) {
    return cmEditor.getValue();
  }
  return els.editor.value;
}

function editorSetValue(content) {
  if (cmEditor) {
    if (cmEditor.getValue() === content) {
      return;
    }

    const cursor = cmEditor.getCursor();
    const scroll = cmEditor.getScrollInfo();
    cmEditor.operation(() => {
      cmEditor.setValue(content);
      const maxLine = Math.max(0, cmEditor.lineCount() - 1);
      const targetLine = Math.min(cursor.line, maxLine);
      const lineText = cmEditor.getLine(targetLine) || "";
      const targetCh = Math.min(cursor.ch, lineText.length);
      cmEditor.setCursor({ line: targetLine, ch: targetCh });
      cmEditor.scrollTo(scroll.left, scroll.top);
    });
    return;
  }
  if (els.editor.value === content) {
    return;
  }

  const start = els.editor.selectionStart;
  const end = els.editor.selectionEnd;
  const scrollTop = els.editor.scrollTop;
  const scrollLeft = els.editor.scrollLeft;
  els.editor.value = content;
  const maxPos = content.length;
  els.editor.selectionStart = Math.min(start, maxPos);
  els.editor.selectionEnd = Math.min(end, maxPos);
  els.editor.scrollTop = scrollTop;
  els.editor.scrollLeft = scrollLeft;
}

function editorSetMode(lang) {
  if (cmEditor) {
    cmEditor.setOption("mode", modeFromLanguage(lang));
  }
}

function editorRefresh() {
  if (cmEditor) {
    cmEditor.refresh();
  }
}

function addActivity(text, cls = "event-sync") {
  const li = document.createElement("li");
  li.className = cls;
  li.textContent = `${new Date().toLocaleTimeString()} - ${text}`;
  els.activityList.prepend(li);
  while (els.activityList.children.length > 30) {
    els.activityList.removeChild(els.activityList.lastChild);
  }
  els.barLastEvent.textContent = text;
}

function showStatus(node, text, mode = "") {
  node.textContent = text;
  node.classList.remove("error", "success");
  if (mode) {
    node.classList.add(mode);
  }
}

function showError(text) {
  els.errorMessage.textContent = text;
  els.errorBanner.style.display = "flex";
  
  clearTimeout(state.errorDismissTimer);
  state.errorDismissTimer = setTimeout(() => {
    els.errorBanner.style.display = "none";
  }, 5000);
}

function setConnected(connected) {
  els.statusBadge.textContent = connected ? "Connected" : "Disconnected";
  els.statusBadge.classList.remove("connected", "disconnected");
  els.statusBadge.classList.add(connected ? "connected" : "disconnected");
  els.reconnectingBanner.style.display = connected ? "none" : "block";
}

function setSync(text, mode = "idle") {
  els.syncStatus.style.display = "block";
  els.syncStatus.classList.remove("conflict");
  if (mode === "conflict") {
    els.syncStatus.classList.add("conflict");
  }
  els.syncStatusText.textContent = text;
  els.barSyncState.textContent = mode;
}

function updateCollaboratorsUI() {
  if (state.username) {
    state.collaboratorSet.add(state.username);
  }
  
  // Use collaboratorSet as the authoritative source for user count
  const userCount = state.collaboratorSet.size || 1;
  els.userCount.textContent = String(userCount);
  els.barPresence.textContent = String(userCount);
  els.userList.innerHTML = "";
  state.collaboratorSet.forEach((name) => {
    const li = document.createElement("li");
    li.textContent = name;
    els.userList.appendChild(li);
  });
}

function updateDocUI() {
  const hasDoc = Number.isInteger(state.docId);
  els.currentDocPanel.style.display = hasDoc ? "block" : "none";
  els.docInfoBar.style.display = hasDoc ? "flex" : "none";
  els.statusBar.style.display = hasDoc ? "flex" : "none";
  els.placeholderState.style.display = hasDoc ? "none" : "flex";
  els.editorContainer.style.display = hasDoc ? "flex" : "none";
  els.collaboratorsPanel.style.display = hasDoc ? "block" : "none";
  els.activityPanel.style.display = hasDoc ? "block" : "none";
  if (hasDoc) {
    editorRefresh();
  }

  els.currentDocTitle.textContent = state.docName || "-";
  els.currentDocId.textContent = Number.isInteger(state.docId) ? String(state.docId) : "-";
  els.sidebarVersion.textContent = Number.isInteger(state.version) ? String(state.version) : "0";

  els.barDocTitle.textContent = state.docName || "-";
  els.barDocId.textContent = Number.isInteger(state.docId) ? String(state.docId) : "-";
  els.barVersion.textContent = Number.isInteger(state.version) ? String(state.version) : "0";
}

function setAuthUI(loggedIn) {
  els.authContent.style.display = loggedIn ? "none" : "block";
  els.authLoggedin.style.display = loggedIn ? "flex" : "none";
  els.docControls.style.display = loggedIn ? "block" : "none";
  if (loggedIn) {
    els.currentUsername.textContent = state.username;
  }
}

function wsSend(msg) {
  if (!state.ws || state.ws.readyState !== WebSocket.OPEN) {
    showError("WebSocket not connected.");
    return;
  }
  state.ws.send(msg);
}

function parseDocPayload(payload) {
  const p1 = payload.indexOf("|");
  const p2 = payload.indexOf("|", p1 + 1);
  const p3 = payload.indexOf("|", p2 + 1);
  if (p1 < 0 || p2 < 0 || p3 < 0) {
    return null;
  }
  const docId = Number(payload.slice(0, p1));
  const version = Number(payload.slice(p1 + 1, p2));
  const len = Number(payload.slice(p2 + 1, p3));
  const content = payload.slice(p3 + 1);
  if (!Number.isInteger(docId) || !Number.isInteger(version) || len !== content.length) {
    return null;
  }
  return { docId, version, content };
}

function getErrorMessage(errorCode) {
  const errorMap = {
    "ERR|INVALID_CREDENTIALS": "Username or password cannot be empty.",
    "ERR|USER_ALREADY_EXISTS": "Username already exists. Please choose a different username.",
    "ERR|REGISTER_FAILED": "Registration failed. Please try again.",
    "ERR|USER_NOT_FOUND": "User not found. Please check your username or register.",
    "ERR|AUTH_FAILED": "Authentication failed. Please try again.",
    "ERR|NOT_AUTHENTICATED": "You must be authenticated to perform this action.",
    "ERR|OPEN_FAILED": "Failed to open document. Please try again.",
    "ERR|NO_DOCUMENT_OPEN": "No document is currently open.",
    "ERR|DOCUMENT_MISMATCH": "Document mismatch. Please open a document first.",
    "ERR|EDIT_FAILED": "Failed to save edit. Please try again.",
    "ERR|BAD_COMMAND": "Invalid command sent to server.",
    "ERR|UNSUPPORTED_COMMAND": "Unsupported command.",
  };
  return errorMap[errorCode] || errorCode;
}

function handleMessage(raw) {
  if (raw === "OK|CONNECTED") {
    setConnected(true);
    showStatus(els.authStatus, "Connected. Please login.", "success");
    return;
  }

  if (raw === "OK|REGISTER") {
    showStatus(els.authStatus, "Registration successful. Now login.", "success");
    addActivity("User registered", "event-sync");
    return;
  }

  if (raw.startsWith("OK|AUTH|")) {
    const parts = raw.split("|");
    state.token = parts[2] || "";
    state.userId = parts[3] ? Number(parts[3]) : null;
    state.connectedUsers = parts[4] ? Number(parts[4]) : 1;
    setAuthUI(true);
    updateCollaboratorsUI();
    showStatus(els.authStatus, `Logged in as ${state.username}.`, "success");
    addActivity(`Authenticated as ${state.username}`, "event-join");
    return;
  }

  if (raw.startsWith("ERR|REGISTER_FAILED") || raw.startsWith("ERR|USER_ALREADY_EXISTS") || raw.startsWith("ERR|INVALID_CREDENTIALS")) {
    const errorMsg = getErrorMessage(raw);
    showStatus(els.authStatus, errorMsg, "error");
    addActivity(errorMsg, "event-conflict");
    return;
  }

  if (raw.startsWith("ERR|USER_NOT_FOUND") || raw.startsWith("ERR|AUTH_FAILED")) {
    const errorMsg = getErrorMessage(raw);
    showStatus(els.authStatus, errorMsg, "error");
    addActivity(errorMsg, "event-conflict");
    return;
  }

  if (raw.startsWith("DOC|")) {
    const doc = parseDocPayload(raw.slice(4));
    if (!doc) {
      showStatus(els.docStatus, "Malformed document payload.", "error");
      return;
    }
    state.docId = doc.docId;
    state.version = doc.version;
    state.lastServerContent = doc.content;
    state.lastSyncContent = doc.content;
    editorSetValue(doc.content);
    
    // Add current user to collaborators when joining
    if (state.username) {
      state.collaboratorSet.add(state.username);
    }
    
    updateDocUI();
    updateCollaboratorsUI();
    showStatus(els.docStatus, `Opened ${state.docName} (v${state.version}).`, "success");
    setSync("All changes synced", "idle");
    els.conflictBanner.style.display = "none";
    const userCount = state.collaboratorSet.size || 1;
    addActivity(`Joined #${state.docId} with ${userCount} user${userCount !== 1 ? 's' : ''}`, "event-join");
    return;
  }

  if (raw.startsWith("OK|EDIT|")) {
    state.version = Number(raw.slice(8));
    state.lastServerContent = editorGetValue();
    updateDocUI();
    setSync(`Saved version ${state.version}`, "idle");
    addActivity(`Edit saved to version ${state.version}`, "event-edit");
    return;
  }

  if (raw.startsWith("UPDATE|")) {
    const p1 = raw.indexOf("|");
    const p2 = raw.indexOf("|", p1 + 1);
    const p3 = raw.indexOf("|", p2 + 1);
    const p4 = raw.indexOf("|", p3 + 1);
    const p5 = raw.indexOf("|", p4 + 1);
    if (p1 < 0 || p2 < 0 || p3 < 0 || p4 < 0 || p5 < 0) {
      return;
    }

    const docId = Number(raw.slice(p1 + 1, p2));
    const version = Number(raw.slice(p2 + 1, p3));
    const editor = raw.slice(p3 + 1, p4);
    const len = Number(raw.slice(p4 + 1, p5));
    const content = raw.slice(p5 + 1);
    if (!Number.isInteger(docId) || !Number.isInteger(version) || len !== content.length) {
      return;
    }

    if (state.docId === docId) {
      // Deduplication: prevent applying same content twice
      const contentHash = hashString(content + "|" + version);
      if (state.receivedContentHashes.has(contentHash)) {
        return; // Already processed this update
      }
      state.receivedContentHashes.add(contentHash);

      // If local text changed since the last confirmed server snapshot,
      // merge the incoming update instead of overwriting local edits.
      const hasUnsyncedLocalEdits = editorGetValue() !== state.lastServerContent;
      
      // Check if this is a new user joining
      const isNewUser = !state.collaboratorSet.has(editor);
      state.collaboratorSet.add(editor);
      if (isNewUser) {
        updateCollaboratorsUI();
        addActivity(`${editor} joined the room`, "event-join");
      }

      if (hasUnsyncedLocalEdits) {
        handleVersionConflict(version, content);
        updateDocUI();
        addActivity(`Merged realtime update from ${editor} (v${version}) with local edits`, "event-sync");
        return;
      }
      
      state.version = version;
      state.lastServerContent = content;
      state.lastSyncContent = content;
      editorSetValue(content);
      updateDocUI();
      
      setSync(`Realtime update from ${editor} (v${version})`, "sync");
      addActivity(`Update from ${editor} (v${version})`, "event-edit");
    }
    return;
  }

  if (raw.startsWith("ERR|VERSION_CONFLICT|")) {
    const body = raw.slice("ERR|VERSION_CONFLICT|".length);
    const p1 = body.indexOf("|");
    const p2 = body.indexOf("|", p1 + 1);
    const p3 = p2 >= 0 ? body.indexOf("|", p2 + 1) : -1;
    if (p1 >= 0 && p2 >= 0) {
      let conflictDocId = state.docId;
      let version = Number(body.slice(0, p1));
      let len = Number(body.slice(p1 + 1, p2));
      let content = body.slice(p2 + 1);

      // New format: docId|version|len|content
      if (p3 >= 0) {
        conflictDocId = Number(body.slice(0, p1));
        version = Number(body.slice(p1 + 1, p2));
        len = Number(body.slice(p2 + 1, p3));
        content = body.slice(p3 + 1);
      }

      if (Number.isInteger(version) && len === content.length && conflictDocId === state.docId) {
        handleVersionConflict(version, content);
        return;
      }
    }
    els.conflictBanner.style.display = "block";
    setSync("Conflict detected: malformed server response", "conflict");
    addActivity("Version conflict - server response invalid", "event-conflict");
    return;
  }

  if (raw.startsWith("ERR|")) {
    const errorMsg = getErrorMessage(raw);
    showError(errorMsg);
    showStatus(els.docStatus, errorMsg, "error");
    setSync("Last operation failed", "error");
    addActivity(errorMsg, "event-conflict");
    return;
  }

}

function connectWebSocket() {
  // Always match page protocol: HTTPS → wss://, HTTP → ws://
  // This works for localhost, ngrok, and any reverse proxy
  const protocol = window.location.protocol === "https:" ? "wss" : "ws";
  const wsUrl = `${protocol}://${window.location.host}/ws`;
  
  console.log(`[WebSocket] Attempting connection to ${wsUrl}`);
  
  const ws = new WebSocket(wsUrl);
  let connected = false;

  // Set a timeout: if no open event after 10 seconds, close and retry
  const connectionTimeout = setTimeout(() => {
    if (!connected) {
      console.warn(`[WebSocket] Connection timeout after 10s. Closing...`);
      ws.close();
    }
  }, 10000);

  ws.onopen = () => {
    connected = true;
    clearTimeout(connectionTimeout);
    console.log(`[WebSocket] Connected successfully!`);
    setConnected(true);
    state.ws = ws;
    // Clear any lingering error messages
    els.errorBanner.style.display = "none";
  };

  ws.onmessage = (event) => {
    handleMessage(String(event.data || ""));
  };

  ws.onerror = (event) => {
    clearTimeout(connectionTimeout);
    const errorMsg = event.reason || "Unknown error";
    console.error(`[WebSocket] Error: ${errorMsg}`, event);
    showError(`WebSocket error: ${errorMsg}. Retrying in 3 seconds...`);
  };

  ws.onclose = (event) => {
    clearTimeout(connectionTimeout);
    console.log(`[WebSocket] Closed (code: ${event.code}, reason: ${event.reason})`);
    setConnected(false);
    state.ws = null;
    
    // Retry connection after 3 seconds if it was not a clean close
    if (event.code !== 1000 && !connected) {
      console.log(`[WebSocket] Scheduling reconnect in 3 seconds...`);
      setTimeout(connectWebSocket, 3000);
    }
  };
}

els.registerBtn.addEventListener("click", () => {
  const username = els.username.value.trim();
  const password = els.password.value;
  if (!username || !password) {
    showStatus(els.authStatus, "Username and password are required.", "error");
    return;
  }
  if (username.length < 3) {
    showStatus(els.authStatus, "Username must be at least 3 characters.", "error");
    return;
  }
  if (password.length < 6) {
    showStatus(els.authStatus, "Password must be at least 6 characters.", "error");
    return;
  }
  wsSend(`REGISTER|${username}|${password}`);
});

els.loginBtn.addEventListener("click", () => {
  const username = els.username.value.trim();
  const password = els.password.value;
  if (!username || !password) {
    showStatus(els.authStatus, "Username and password required.", "error");
    return;
  }
  state.username = username;
  state.collaboratorSet = new Set([username]);
  wsSend(`AUTH|${username}|${password}`);
});

els.disconnectAuthBtn.addEventListener("click", () => {
  if (state.ws && state.ws.readyState === WebSocket.OPEN) {
    state.ws.close();
  }
  state.username = "";
  state.token = "";
  state.userId = null;
  state.docName = "";
  state.docId = null;
  state.version = null;
  state.collaboratorSet = new Set();
  setAuthUI(false);
  updateDocUI();
  updateCollaboratorsUI();
  showStatus(els.authStatus, "Disconnected. Reconnecting...", "");
  connectWebSocket();
});

els.connectBtn.addEventListener("click", () => {
  const docTitle = els.docTitle.value.trim();
  if (!docTitle) {
    showStatus(els.docStatus, "Document title required.", "error");
    return;
  }
  state.docName = docTitle;
  wsSend(`OPEN|${docTitle}`);
});

els.reloadServerBtn.addEventListener("click", () => {
  editorSetValue(state.lastServerContent);
  els.conflictBanner.style.display = "none";
  setSync("Loaded latest server version", "idle");
  addActivity("Reloaded server version after conflict", "event-conflict");
});

els.retryEditBtn.addEventListener("click", () => {
  if (!state.pendingRetry || !Number.isInteger(state.docId) || !Number.isInteger(state.version)) {
    showError("Nothing to retry.");
    return;
  }
  wsSend(`EDIT|${state.docId}|${state.version}|${state.pendingRetry.length}|${state.pendingRetry}`);
  els.conflictBanner.style.display = "none";
  setSync("Retrying edit...", "syncing");
  addActivity("Retrying edit after conflict", "event-conflict");
});

els.compareBtn.addEventListener("click", () => {
  const serverPreview = state.lastServerContent.slice(0, 200).replace(/\n/g, " ");
  const localPreview = editorGetValue().slice(0, 200).replace(/\n/g, " ");
  showError(`Server: ${serverPreview} || Local: ${localPreview}`);
});

els.closeErrorBtn.addEventListener("click", () => {
  clearTimeout(state.errorDismissTimer);
  els.errorBanner.style.display = "none";
});

initEditor();
setAuthUI(false);
updateDocUI();
updateCollaboratorsUI();
connectWebSocket();
