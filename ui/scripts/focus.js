"use strict";
// Transport and the minimal view never depend on a preset being installed.
function createFocusView() {
  const panel = $("focusView"), shell = document.querySelector(".shell"), trigger = $("cover");
  const root = $("focusContent"), background = $("focusBackground"), picker = $("focusPreset");
  const menu = $("focusPresetMenu"), tool = $("focusPresetTool");
  let selected = "", preferred;
  const factories = new Map();
  let revisions = new Map();
  function hideMenu(restore = false) {
    menu.hidden = true; tool.setAttribute("aria-expanded", "false");
    if (restore) tool.focus();
  }
  function showMenu() {
    if (tool.hidden) return;
    menu.hidden = false; tool.setAttribute("aria-expanded", "true");
    picker.querySelector('[aria-checked="true"]')?.focus();
  }
  tool.onclick = () => menu.hidden ? showMenu() : hideMenu(true);
  tool.onkeydown = e => {
    if (e.key === "ArrowDown" || e.key === "ArrowUp") { e.preventDefault(); showMenu(); }
  };
  picker.onkeydown = e => {
    const items = [...picker.children], i = items.indexOf(document.activeElement);
    const next = {ArrowDown: (i+1)%items.length, ArrowUp: (i+items.length-1)%items.length,
      Home: 0, End: items.length-1}[e.key];
    if (next !== undefined) { e.preventDefault(); items[next].focus(); }
  };
  document.addEventListener("pointerdown", e => {
    if (!menu.hidden && !tool.contains(e.target) && !menu.contains(e.target)) hideMenu();
  });
  menu.addEventListener("focusout", e => {
    if (e.relatedTarget !== tool && !menu.contains(e.relatedTarget)) hideMenu();
  });
  let catalogue = "", generation = 0, instance, sheet, lifecycle, pending, listening = false;
  function discover(presets) {
    const key = JSON.stringify(presets);
    if (catalogue === key) return;
    const previous = selected, oldRevision = revisions.get(selected);
    const next = new Map(presets.map(p => [p.id, p.revision || ""]));
    for (const id of factories.keys()) if (revisions.get(id) !== next.get(id)) factories.delete(id);
    revisions = next;
    catalogue = key;
    hideMenu();
    picker.replaceChildren();
    for (const {id,name} of [{id: "", name: "简洁"}, ...presets]) {
      const b = document.createElement("button");
      b.type = "button"; b.tabIndex = -1; b.dataset.id = id; b.setAttribute("role", "menuitemradio");
      const label = document.createElement("span"); label.textContent = name; b.append(label);
      b.insertAdjacentHTML("beforeend", icon("selectedTick"));
      b.onclick = () => {
        hideMenu(true);
        if (selected === id) return;
        preferred = selected = id;
        try { localStorage.setItem("focusPreset", id); } catch {}
        labelPicker(); mount(true);
      };
      picker.append(b);
    }
    if (preferred === undefined) {
      try { preferred = localStorage.getItem("focusPreset") ?? undefined; } catch {}
      preferred ??= presets[0]?.id;
    }
    selected = revisions.has(preferred) ? preferred : "";
    tool.hidden = !presets.length;
    labelPicker();
    if (!panel.hidden && (selected !== previous || revisions.get(selected) !== oldRevision)) mount();
  }
  let exitTimer = 0;
  function cancelExit() { clearTimeout(exitTimer); exitTimer = 0; }
  function stop() {
    cancelExit();
    ++generation;
    lifecycle?.abort(); lifecycle = null;
    if (listening) { listening = false; send("levels off"); }
    try { instance?.dispose?.(); } catch (error) { console.warn(error); }
    instance = null; sheet?.remove(); sheet = null;
    for (const slot of [root, background]) {
      slot.replaceChildren(); slot.removeAttribute("style"); slot.className = "";
      delete slot.dataset.cover; // renderCover caches the URL on its target
    }
    delete document.body.dataset.focusPreset;
  }
  function labelPicker() {
    for (const b of picker.children) {
      const checked = b.dataset.id === selected;
      b.setAttribute("aria-checked", String(checked));
      if (checked) tool.title = tool.ariaLabel = `切换预设（当前：${b.textContent}）`;
    }
  }
  function basic() {
    const title = document.createElement("h2"); title.className = "basicFocusTitle";
    title.textContent = trackLabel.textContent; root.replaceChildren(title);
  }
  function failed(error) {
    console.warn("Focus preset unavailable:", error);
    stop();
    if (!pending) { selected = ""; labelPicker(); }
    basic(); toast("预设无法加载，已切换到简洁模式");
  }
  function asset(el, url) {
    return new Promise((resolve, reject) => {
      el.onload = () => resolve(el); el.onerror = () => reject(new Error(url));
      if (el.tagName === "SCRIPT") el.src = url; else el.href = url;
      document.head.append(el);
    });
  }
  function cancelMount() {
    pending?.sheet?.remove(); pending = undefined;
  }
  function activate(id, create, style) {
    stop();
    if (!create) { basic(); update(); return; }
    const token = generation;
    sheet = style; sheet.media = "all"; document.body.dataset.focusPreset = id;
    lifecycle = new AbortController();
    instance = create({root, background, reduceMotion, signal: lifecycle.signal, getSettings: () => presetPreferences(id), renderCover: el => { const t = current(); if (t) cover(el, t); },
      requestLevels(on, options) {
        if (generation !== token) return;
        const want = !!on && !document.hidden && !reduceMotion.matches && !!state.playing && !state.paused;
        const mode = want && (options?.spectrum ? "spectrum" : "on");
        if (mode !== listening) { listening = mode; send(mode ? `levels ${mode} ${id}` : "levels off"); }
      }
    });
    if (typeof instance?.update !== "function") throw new Error("missing update");
    update();
  }
  async function mount(animate = false) {
    cancelMount();
    const id = selected, load = pending = {};
    function commit(create, error) {
      if (pending !== load || !isOpen()) return;
      const apply = () => {
        if (pending !== load) return;
        pending = undefined;
        if (error) { load.sheet?.remove(); failed(error); return; }
        try { activate(id, create, load.sheet); } catch (error) { failed(error); }
      };
      if (animate) runTransition("preset", apply); else apply();
    }
    if (!id) { commit(); return; }
    const base = `https://${id}.focus.nicomusic.local/`;
    const version = revisions.get(id) ? "?v=" + encodeURIComponent(revisions.get(id)) : "";
    try {
      // Keep the old scene and its audio subscription until the replacement is ready.
      load.sheet = document.createElement("link"); load.sheet.rel = "stylesheet"; load.sheet.media = "not all";
      const css = asset(load.sheet, base + "style.css" + version);
      if (!factories.has(id)) {
        const script = document.createElement("script");
        factories.set(id, asset(script, base + "preset.js" + version).then(() => {
          if (typeof script.mountFocus !== "function") throw new Error("missing mountFocus");
          return script.mountFocus;
        }).finally(() => script.remove()));
      }
      const [, create] = await Promise.all([css, factories.get(id)]);
      commit(create);
    } catch (error) { commit(null, error); }
  }
  function update() {
    const t = current(); trigger.disabled = !t;
    if (panel.hidden) return;
    const playing = !!t && !!state.playing && !state.paused;
    if (listening && (!playing || document.hidden || reduceMotion.matches)) {
      listening = false; send("levels off");
    }
    panel.classList.toggle("playing", playing);
    if (!t) {
      // At end of queue there is no current cover to render. Keep the last scene
      // mounted just long enough to finish its playback-state transition.
      const ms = Number(instance?.exitFadeMs);
      if (state.index >= 0 || !(ms > 0)) return close();
      if (exitTimer) return;
      exitTimer = setTimeout(close, Math.min(ms, 2000));
    } else if (exitTimer) cancelExit();
    if (!instance) { if (root.firstChild) root.firstChild.textContent = trackLabel.textContent; return; }
    try { instance.update({title: trackLabel.textContent, playing, progress: state.duration > 0 ? Math.max(0, Math.min(1, state.elapsed/state.duration)) : 0}); }
    catch (error) { failed(error); }
  }
  function showFocus(show) {
    if (show) {
      if (!current()) return; // Playback may have ended while taking the snapshot.
      shell.hidden = true; panel.hidden = background.hidden = false;
      trigger.setAttribute("aria-expanded", "true"); basic();
      if (selected) mount();
      update(); panel.focus();
    } else {
      hideMenu(); cancelMount(); stop(); panel.hidden = background.hidden = true; shell.hidden = false;
      trigger.setAttribute("aria-expanded", "false"); (trigger.disabled ? $("query") : trigger).focus();
    }
  }
  const transitionStyle = document.documentElement.dataset;
  let transition, requested;
  const isOpen = () => requested ?? !panel.hidden;
  function clearTransition() {
    transition?.skipTransition();
    transition = requested = undefined;
    delete transitionStyle.focusTransition;
  }
  function runTransition(kind, apply, openRequest) {
    clearTransition();
    if (reduceMotion.matches || document.hidden || !document.startViewTransition) return apply();

    // Capture the outgoing scene (including preset background) before changing the live UI.
    transitionStyle.focusTransition = kind;
    const next = document.startViewTransition(() => {
      // A skipped transition still calls its updater; ignore superseded requests.
      if (transition !== next) return;
      requested = undefined;
      if (kind === "preset") transitionStyle.focusTransition = "preset-live";
      apply();
    });
    transition = next;
    requested = openRequest;
    const clear = () => { if (transition === next) clearTransition(); };
    next.finished.then(clear, clear);
  }
  function setOpen(show) {
    if (show === isOpen() || (show && !current())) return;
    if (show === !panel.hidden) {
      clearTransition();
      if (show && pending) mount(true); // A reversed exit may have delayed the preset swap.
      return;
    }
    runTransition(show ? "enter" : "exit", () => showFocus(show), show);
  }
  const open = () => setOpen(true), close = () => setOpen(false);
  trigger.onclick = () => isOpen() ? close() : open();
  $("focusBack").onclick = close;
  document.addEventListener("keydown", e => {
    if (e.key === "Escape" && !menu.hidden) { e.preventDefault(); hideMenu(true); return; }
    if (isOpen() && e.key === "Escape" && !document.querySelector("dialog[open]")) { e.preventDefault(); close(); }
  });
  document.addEventListener("visibilitychange", update);
  reduceMotion.addEventListener("change", () => {
    if (reduceMotion.matches) transition?.skipTransition();
    update();
  });
  return {open, close, update, discover, levels(value, spectrum) {
    try { if (listening) instance?.levels?.(value, spectrum); } catch (error) { failed(error); }
  }};
}
