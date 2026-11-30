"use strict";
function createEqualizerPanel(send) {
  const el = id => document.getElementById(id), modes = el("eqMode"), reset = el("eqReset");
  const button = el("eqButton"), dialog = el("eqDialog"), choices = el("eqPresets");
  const sliders = [el("eqPreamp")], outputs = [dialog.querySelector('output[for="eqPreamp"]')];
  const presets = new Map();
  let mode = "off", lastPreset = "flat", custom, dirty = false, previewTimer, request = 0;
  const db = n => `${n > 0 ? "+" : ""}${n.toFixed(1)}`;
  button.onclick = () => { dialog.showModal(); if (!modes.disabled) modes.querySelector(":checked").focus(); };

  function addBand(hz) {
    const row = document.createElement("div"), input = document.createElement("input");
    const label = document.createElement("label"), output = document.createElement("output");
    row.className = "eqBand";
    input.type = "range"; input.min = "-20"; input.max = "20"; input.step = "0.1";
    input.id = `eqBand${hz}`; input.setAttribute("aria-label", `${hz} Hz 增益`);
    label.htmlFor = input.id; output.setAttribute("for", input.id);
    label.textContent = hz < 1000 ? `${hz} Hz` : `${hz / 1000} kHz`;
    row.append(output, input, label); el("eqBands").append(row);
    sliders.push(input); outputs.push(output);
  }
  function addPreset(p) {
    const label = document.createElement("label"), radio = document.createElement("input"), text = document.createElement("span");
    radio.type = "radio"; radio.name = "eqPreset"; radio.value = p.id; text.textContent = p.label;
    label.append(radio, text); choices.append(label); presets.set(p.id, p);
  }
  function render() {
    const editing = mode === "custom", category = presets.has(mode) ? "preset" : mode;
    for (const input of modes.elements) input.checked = input.value === category;
    for (const input of choices.querySelectorAll("input")) input.checked = input.value === mode;
    button.toggleAttribute("data-enabled", mode !== "off");
    button.title = mode === "off" ? "均衡器" : `均衡器：${editing ? "自定义" : presets.get(mode).label}`;
    el("eqLibrary").hidden = editing; el("eqControls").hidden = !editing;
    if (!editing) return;
    reset.disabled = custom.every((n, i) => n === presets.get("flat").curve[i]);
    custom.forEach((n, i) => {
      sliders[i].value = n; sliders[i].setAttribute("aria-valuetext", `${db(n)} dB`);
      outputs[i].value = i === 0 ? `${db(n)} dB` : db(n);
    });
  }
  const args = () => mode === "custom" ? `custom ${custom.join(" ")}` : mode;
  function commit() {
    clearTimeout(previewTimer); previewTimer = undefined; dirty = false;
    send(`eq-set ${++request} ${args()}`);
  }
  function choose(next) {
    if (dirty) commit();
    mode = next;
    if (presets.has(next)) lastPreset = next;
    render(); commit();
  }
  modes.onchange = ({target}) => choose(target.value === "preset" ? lastPreset : target.value);
  choices.onchange = ({target}) => choose(target.value);
  function edit() {
    if (mode !== "custom") return;
    custom = sliders.map(slider => Number(slider.value)); dirty = true;
    render();
    if (previewTimer === undefined) previewTimer = setTimeout(() => {
      previewTimer = undefined; if (dirty) send(`eq-preview ${args()}`);
    }, 120);
  }
  function resetBand(i) {
    if (mode !== "custom") return;
    custom[i] = presets.get("flat").curve[i]; render(); commit();
  }
  reset.onclick = () => { custom = [...presets.get("flat").curve]; render(); commit(); };
  dialog.addEventListener("close", () => { if (dirty) commit(); });
  return {message(msg) {
    if (msg.presets && !presets.size) {
      msg.presets.forEach(addPreset); msg.frequencies.forEach(addBand); modes.disabled = false; el("eqUnavailable").hidden = true;
      sliders.forEach((slider, i) => {
        slider.title = "双击或按 Delete 复位"; slider.setAttribute("aria-keyshortcuts", "Delete");
        slider.oninput = edit; slider.onchange = () => { if (dirty) commit(); };
        slider.ondblclick = () => resetBand(i);
        slider.onkeydown = e => { if (e.key === "Delete") { e.preventDefault(); resetBand(i); } };
      });
    }
    if (!presets.size || dirty || (msg.request && msg.request !== request)) return;
    mode = msg.mode; custom = msg.custom;
    if (presets.has(mode)) lastPreset = mode;
    render();
    el("eqError").textContent = msg.error || ""; el("eqError").hidden = !msg.error;
  }};
}
