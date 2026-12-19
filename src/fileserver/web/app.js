/* Inkwell Files: local web UI, no external assets or network requests. */
(function () {
  "use strict";

  let currentPath = "";
  let busy = false;

  const $ = (id) => document.getElementById(id);
  const loginBox = $("login");
  const manager = $("manager");
  const crumbs = $("crumbs");
  const entriesEl = $("entries");
  const emptyEl = $("empty");
  const errorEl = $("error");
  const summaryEl = $("summary");
  const libraryEl = $("library");
  const drop = $("drop");
  const progress = $("progress");
  const uploadStatus = $("upload-status");
  const overwriteBox = $("overwrite");
  const fileInput = $("files");

  function fmtBytes(n) {
    n = Number(n) || 0;
    if (n < 1024) return n + " B";
    const units = ["KB", "MB", "GB", "TB"];
    let u = -1;
    do { n /= 1024; u++; } while (n >= 1024 && u < units.length - 1);
    return n.toFixed(n < 10 ? 1 : 0) + " " + units[u];
  }

  function showLogin() {
    loginBox.classList.remove("hidden");
    manager.classList.add("hidden");
    summaryEl.textContent = "Enter the PIN from the Kindle screen.";
    $("pin").focus();
  }

  function showError(msg) {
    errorEl.textContent = msg || "";
  }

  async function api(method, url, body) {
    const opts = { method, credentials: "same-origin", headers: {} };
    if (body !== undefined) {
      opts.headers["Content-Type"] = "application/json";
      opts.body = JSON.stringify(body);
    }
    const r = await fetch(url, opts);
    if (r.status === 401) {
      showLogin();
      throw new Error("PIN required");
    }
    let data = null;
    try { data = await r.json(); } catch (e) { data = null; }
    if (!r.ok) throw new Error((data && data.error) || ("Request failed (" + r.status + ")"));
    return data;
  }

  function renderCrumbs(path) {
    crumbs.textContent = "";
    const root = document.createElement("button");
    root.type = "button";
    root.className = "crumb";
    root.textContent = "Files";
    root.addEventListener("click", () => load(""));
    crumbs.appendChild(root);
    if (!path) return;
    const parts = path.split("/");
    let acc = "";
    parts.forEach((part, i) => {
      acc = acc ? acc + "/" + part : part;
      const b = document.createElement("button");
      b.type = "button";
      b.className = "crumb";
      b.textContent = part;
      if (i < parts.length - 1) b.addEventListener("click", () => load(acc));
      else b.disabled = true;
      crumbs.appendChild(b);
    });
  }

  function renderLibrary(lib) {
    if (!lib) { libraryEl.textContent = ""; return; }
    const count = lib.files || 0;
    let text = "Library: " + count + " book" + (count === 1 ? "" : "s") + " in documents/";
    if (lib.scanned_at) text += " (refreshed just now)";
    if (lib.supported_ext) text += " · Books formats: " + lib.supported_ext.join(" ");
    libraryEl.textContent = text;
  }

  function renderEntries(data) {
    entriesEl.textContent = "";
    const entries = data.entries || [];
    emptyEl.classList.toggle("hidden", entries.length > 0);
    for (const ent of entries) {
      const li = document.createElement("li");
      li.className = "entry";
      const main = document.createElement("div");
      main.className = "entry-main";
      const name = document.createElement("span");
      name.className = "entry-name" + (ent.type === "dir" || ent.type === "root" ? " dir" : "");
      name.textContent = ent.type === "dir" || ent.type === "root" ? ent.name + "/" : ent.name;
      if (ent.type === "dir" || ent.type === "root") {
        name.title = "Open folder";
        name.addEventListener("click", () => {
          const next = ent.type === "root" ? ent.name : (data.path ? data.path + "/" + ent.name : ent.name);
          load(next);
        });
      }
      main.appendChild(name);
      const meta = document.createElement("span");
      meta.className = "entry-meta";
      if (ent.type === "file") {
        meta.textContent = fmtBytes(ent.size);
        if (ent.supported) {
          const badge = document.createElement("span");
          badge.className = "badge";
          badge.textContent = "Books";
          meta.appendChild(badge);
        }
      } else {
        meta.textContent = ent.type === "root" ? "folder" : "";
      }
      main.appendChild(meta);
      li.appendChild(main);

      const actions = document.createElement("div");
      actions.className = "entry-actions";
      if (ent.type !== "root") {
        const rename = document.createElement("button");
        rename.type = "button";
        rename.className = "ghost";
        rename.textContent = "Rename";
        rename.addEventListener("click", () => renameEntry(ent));
        actions.appendChild(rename);
        const del = document.createElement("button");
        del.type = "button";
        del.className = "danger";
        del.textContent = "Delete";
        del.addEventListener("click", () => deleteEntry(ent));
        actions.appendChild(del);
      }
      li.appendChild(actions);
      entriesEl.appendChild(li);
    }
  }

  function setBusy(on) {
    busy = on;
    $("upload").disabled = on;
    $("mkdir").disabled = on;
    $("refresh").disabled = on;
  }

  async function load(path) {
    showError("");
    try {
      const data = await api("GET", "/api/files?path=" + encodeURIComponent(path || ""));
      currentPath = data.path || "";
      loginBox.classList.add("hidden");
      manager.classList.remove("hidden");
      renderCrumbs(currentPath);
      renderLibrary(data.library);
      const free = fmtBytes(data.free_bytes) + " free of " + fmtBytes(data.total_bytes);
      summaryEl.textContent = "Open on this Wi-Fi network · " + free;
      renderEntries(data);
    } catch (e) {
      if (e.message !== "PIN required") showError(e.message);
    }
  }

  async function renameEntry(ent) {
    if (busy) return;
    const next = prompt("New name for " + ent.name, ent.name);
    if (!next || next === ent.name) return;
    const base = currentPath ? currentPath + "/" : "";
    try {
      setBusy(true);
      await api("POST", "/api/rename", { from: base + ent.name, to: base + next, overwrite: false });
      await load(currentPath);
    } catch (e) {
      showError(e.message);
    } finally { setBusy(false); }
  }

  async function deleteEntry(ent) {
    if (busy) return;
    const label = (ent.type === "dir" ? "folder " : "file ") + ent.name;
    const recursive = ent.type === "dir";
    const question = recursive
      ? "Delete " + label + " and everything inside it? This cannot be undone."
      : "Delete " + label + "? This cannot be undone.";
    if (!confirm(question)) return;
    const full = (currentPath ? currentPath + "/" : "") + ent.name;
    try {
      setBusy(true);
      await api("POST", "/api/delete", { path: full, recursive: recursive, confirm: true });
      await load(currentPath);
    } catch (e) {
      showError(e.message);
    } finally { setBusy(false); }
  }

  async function mkdir() {
    if (busy) return;
    const name = prompt("Name of the new folder");
    if (!name) return;
    const full = (currentPath ? currentPath + "/" : "") + name;
    try {
      setBusy(true);
      await api("POST", "/api/mkdir", { path: full });
      await load(currentPath);
    } catch (e) {
      showError(e.message);
    } finally { setBusy(false); }
  }

  function uploadFiles(fileList) {
    if (busy) return;
    const files = Array.from(fileList || []);
    if (!files.length) { uploadStatus.textContent = "Choose one or more files first."; return; }
    setBusy(true);
    showError("");
    progress.classList.remove("hidden");
    progress.value = 0;
    uploadStatus.textContent = "Uploading " + files.length + " file" + (files.length === 1 ? "" : "s") + "...";

    const form = new FormData();
    for (const f of files) form.append("files", f, f.name);

    let url = "/api/upload?path=" + encodeURIComponent(currentPath || "documents");
    if (overwriteBox.checked) url += "&overwrite=1";

    const xhr = new XMLHttpRequest();
    xhr.open("POST", url);
    xhr.withCredentials = true;
    xhr.upload.onprogress = (ev) => {
      if (ev.lengthComputable) {
        progress.value = Math.round(ev.loaded * 100 / ev.total);
        uploadStatus.textContent = "Uploading " + fmtBytes(ev.loaded) + " of " + fmtBytes(ev.total) + "...";
      }
    };
    xhr.onload = async () => {
      setBusy(false);
      let data = null;
      try { data = JSON.parse(xhr.responseText); } catch (e) { data = null; }
      if (xhr.status === 401) {
        progress.classList.add("hidden");
        uploadStatus.textContent = "";
        showLogin();
        return;
      }
      if (xhr.status >= 200 && xhr.status < 300) {
        progress.value = 100;
        const uploaded = (data && data.uploaded) || [];
        const names = uploaded.map((u) => u.name).join(", ");
        uploadStatus.textContent = "Uploaded " + (uploaded.length || files.length) + " file(s)" + (names ? ": " + names : "");
        fileInput.value = "";
        await load(currentPath);
        setTimeout(() => progress.classList.add("hidden"), 900);
      } else {
        progress.classList.add("hidden");
        uploadStatus.textContent = "";
        showError((data && data.error) || ("Upload failed (" + xhr.status + ")"));
      }
    };
    xhr.onerror = () => {
      setBusy(false);
      progress.classList.add("hidden");
      uploadStatus.textContent = "";
      showError("The upload connection was interrupted.");
    };
    xhr.send(form);
  }

  $("login-form").addEventListener("submit", async (ev) => {
    ev.preventDefault();
    const pin = $("pin").value.trim();
    $("login-error").textContent = "";
    try {
      const r = await fetch("/api/login", {
        method: "POST",
        credentials: "same-origin",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ pin })
      });
      const data = await r.json().catch(() => null);
      if (!r.ok) throw new Error((data && data.error) || "Invalid PIN");
      $("pin").value = "";
      await load(currentPath);
    } catch (e) {
      $("login-error").textContent = e.message;
    }
  });

  $("refresh").addEventListener("click", () => load(currentPath));
  $("mkdir").addEventListener("click", mkdir);
  $("upload").addEventListener("click", () => uploadFiles(fileInput.files));
  fileInput.addEventListener("change", () => {
    if (fileInput.files.length) uploadStatus.textContent = fileInput.files.length + " file(s) selected.";
  });

  ["dragenter", "dragover"].forEach((name) => {
    drop.addEventListener(name, (ev) => {
      ev.preventDefault();
      drop.classList.add("over");
    });
  });
  ["dragleave", "drop"].forEach((name) => {
    drop.addEventListener(name, (ev) => {
      ev.preventDefault();
      drop.classList.remove("over");
    });
  });
  drop.addEventListener("drop", (ev) => {
    if (ev.dataTransfer && ev.dataTransfer.files) uploadFiles(ev.dataTransfer.files);
  });
  drop.addEventListener("keydown", (ev) => {
    if (ev.key === "Enter" || ev.key === " ") {
      ev.preventDefault();
      fileInput.click();
    }
  });

  load("");
})();
