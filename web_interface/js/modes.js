'use strict';
let modes = [];
const sliders = [
    ['red', value => setChannel(0, value)], ['green', value => setChannel(1, value)],
    ['blue', value => setChannel(2, value)], ['speed', setSpeed], ['brightness', setBrightness]
];
const modeButtons = [];
const dragging = new Set();
function updateControls() {
    const values = [...devColor, devSpeed, devBrghtns];
    sliders.forEach(([key], i) => { const input = _('rng_' + key); if (input && !dragging.has(input)) { input.value = values[i]; _('val_' + key).value = input.value; input.style.setProperty('--fill', input.value / 255 * 100 + '%'); } });
    modeButtons.forEach((button, i) => {
        button.classList.toggle('green', i === devmode);
        button.setAttribute('aria-pressed', String(i === devmode));
    });
}
function drawControls() {
    const root = _('sliders'); root.replaceChildren();
    for (const [key, setter] of sliders) {
        const row = element('div', undefined, 'slider-row'), label = element('label', lang(key)), input = element('input');
        input.type = 'range'; input.id = 'rng_' + key; input.min = '0'; input.max = '255';
        label.htmlFor = input.id;
        input.addEventListener('pointerdown', () => dragging.add(input));
        for (const event of ['pointerup', 'pointercancel', 'lostpointercapture', 'blur']) input.addEventListener(event, () => dragging.delete(input));
        const output = element('output', '0', 'slider-value');
        output.id = 'val_' + key; output.setAttribute('for', input.id);
        input.addEventListener('input', () => { output.value = input.value; input.style.setProperty('--fill', input.value / 255 * 100 + '%'); setter(input.value); });
        row.append(label, input, output); root.appendChild(row);
    }
    const list = _('modes'); list.removeAttribute('data-translate'); list.replaceChildren();
    _('effect_count').textContent = modes.length; modeButtons.length = 0;
    modes.forEach((name, i) => {
        const button = element('button', name);
        button.addEventListener('click', () => { set_mode(i); updateControls(); });
        list.appendChild(button); modeButtons.push(button);
    });
    updateControls();
}
async function load() {
    const data = await apiGetJson('modes.json');
    if (!data || !Array.isArray(data.names) || !data.names.length || !data.names.every(name => typeof name === 'string')) throw new Error(lang('invalid_response'));
    modes = data.names; modeLimit = modes.length;
    await refreshValues(); drawControls(); startStatePolling(updateControls);
}
