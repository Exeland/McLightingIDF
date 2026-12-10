'use strict';
const sliders = [
    ['red', value => setChannel(0, value)], ['green', value => setChannel(1, value)],
    ['blue', value => setChannel(2, value)], ['speed', setSpeed], ['brightness', setBrightness]
];
const modeButtons = [];
const dragging = new Set();
function updateControls() {
    if (!devLightOn) dragging.clear();
    const values = [...devColor, devSpeed, devBrghtns];
    sliders.forEach(([key], i) => {
        const input = _('rng_' + key);
        input.disabled = !devLightOn;
        if (dragging.has(input)) return;
        input.value = values[i];
        _('val_' + key).value = input.value;
        input.style.setProperty('--fill', input.value / 255 * 100 + '%');
    });
    modeButtons.forEach((button, i) => {
        button.disabled = !devLightOn;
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
        input.addEventListener('input', () => { if (input.disabled) return; output.value = input.value; input.style.setProperty('--fill', input.value / 255 * 100 + '%'); setter(input.value); if (['red', 'green', 'blue'].includes(key)) updateColorForm(); });
        row.append(label, input, output); root.appendChild(row);
    }
}
function drawEffects(list, count, modes) {
    list.removeAttribute('data-translate');
    list.replaceChildren();
    count.textContent = modes.length;
    modes.forEach(({name, id}) => {
        const button = element('button', name);
        button.addEventListener('click', () => { set_mode(id); updateControls(); });
        list.appendChild(button); modeButtons[id] = button;
    });
}
function updateModePage() { updateControls(); updateColorAvailability(); updateColorForm(); }
async function load() {
    const data = await apiGetJson('modes.json');
    if (!data || !Array.isArray(data.names) || !data.names.length || !data.names.every(name => typeof name === 'string')) throw new Error(lang('invalid_response'));
    if (!Array.isArray(data.dimensions) || data.dimensions.length !== data.names.length ||
        !data.dimensions.every(dimension => dimension === 1 || dimension === 2)) throw new Error(lang('invalid_response'));
    const modes = data.names.map((name, id) => ({name, id, dimension: data.dimensions[id]}));
    modeLimit = modes.length;
    await refreshValues();
    drawControls();
    drawEffects(_('modes'), _('effect_count'), modes.filter(mode => mode.dimension === 1));
    drawEffects(_('spatial_modes'), _('spatial_effect_count'), modes.filter(mode => mode.dimension === 2));
    drawWheel();
    updateModePage();
    const power = _('lightPower');
    power.onchange = () => {
        devLightOn = power.checked;
        queueCommand('power', devLightOn ? 'setpower ON' : 'setpower OFF');
        updateModePage();
    };
    startStatePolling(updateModePage);
}
