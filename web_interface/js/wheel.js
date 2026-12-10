'use strict';
let canvas, context, activePointer = null;
const rgbIds = ['rgb_r','rgb_g','rgb_b'];
const colors = ['FF0000','FF8000','FFFF00','80FF00','00FF00','00FF80','00FFFF','0080FF','0000FF','8000FF','FF00FF','FF0080','FFFFFF','808080','000000'];
function updateColorForm() {
    const hex = '#' + devColor.map(v => v.toString(16).padStart(2, '0')).join('').toUpperCase();
    const el = _('sel_color'); el.style.backgroundColor = hex;
    el.style.color = devColor[0] * .299 + devColor[1] * .587 + devColor[2] * .114 > 140 ? '#000' : '#fff';
    el.textContent = hex;
    rgbIds.forEach((id, i) => { const input = _(id); if (document.activeElement !== input) input.value = devColor[i]; });
    const marker = _('wheel_marker');
    // The wheel represents hue and saturation at full value; dim colors keep
    // their exact RGB values in the preview and numeric fields.
    const [r,g,b] = devColor, max = Math.max(r,g,b), min = Math.min(r,g,b), delta = max-min;
    marker.hidden = max === 0;
    if (max === 0) return;
    let hue = 0;
    if (delta) {
        if (max === r) hue = (g-b)/delta;
        else if (max === g) hue = 2+(b-r)/delta;
        else hue = 4+(r-g)/delta;
    }
    const angle = hue * Math.PI / 3, radius = (canvas.width-10)/2 * delta/max;
    marker.style.left = (50 + 100*radius*Math.cos(angle)/canvas.width) + '%';
    marker.style.top = (50 + 100*radius*Math.sin(angle)/canvas.height) + '%';
}
function updateColorAvailability() {
    canvas.setAttribute('aria-disabled', String(!devLightOn));
    if (!devLightOn) activePointer = null;
    rgbIds.forEach(id => { _(id).disabled = !devLightOn; });
    for (const button of _('colorPalette').children) button.disabled = !devLightOn;
}
function selectColor(color) { setColor(color); updateModePage(); }
function pickColor(event) {
    if (!devLightOn) return;
    const rect = canvas.getBoundingClientRect();
    if (!rect.width || !rect.height) return;
    const x = Math.floor((event.clientX - rect.left) * canvas.width / rect.width);
    const y = Math.floor((event.clientY - rect.top) * canvas.height / rect.height);
    if (x < 0 || y < 0 || x >= canvas.width || y >= canvas.height || Math.hypot(x - canvas.width / 2, y - canvas.height / 2) > (canvas.width - 10) / 2 - 1) return;
    const pixel = context.getImageData(x, y, 1, 1).data;
    if (pixel[3] === 255) selectColor(Array.from(pixel.slice(0, 3)));
}
function drawWheel() {
    canvas = _('myCanvas'); context = canvas.getContext('2d');
    const x = canvas.width / 2, y = canvas.height / 2, radius = (canvas.width - 10) / 2;
    for (let angle = 0; angle <= 360; angle++) {
        context.beginPath(); context.moveTo(x, y);
        context.arc(x, y, radius, (angle - 2) * Math.PI / 180, angle * Math.PI / 180);
        context.closePath(); context.fillStyle = 'hsl(' + angle + ',100%,50%)'; context.fill();
    }
    const saturation = context.createRadialGradient(x, y, 0, x, y, radius);
    saturation.addColorStop(0, 'white'); saturation.addColorStop(1, 'rgba(255,255,255,0)');
    context.beginPath(); context.arc(x, y, radius, 0, 2 * Math.PI); context.fillStyle = saturation; context.fill();
    // The exact centre is white even when a CSS-scaled pointer lands on an adjacent pixel.
    context.fillStyle = 'white'; context.fillRect(x-2,y-2,4,4);
    rgbIds.forEach((id, i) => {
        const input = _(id);
        input.addEventListener('change', () => {
            if (!byteValue(input.valueAsNumber)) { input.value = devColor[i]; return; }
            setChannel(i, input.valueAsNumber); input.value = devColor[i]; updateModePage();
        });
        input.addEventListener('keydown', e => { if (e.key === 'Enter') input.blur(); });
    });
    canvas.addEventListener('pointerdown', e => {
        if (!devLightOn || activePointer !== null || e.button !== 0) return;
        activePointer = e.pointerId; canvas.setPointerCapture(e.pointerId); pickColor(e);
    });
    canvas.addEventListener('pointermove', e => { if (e.pointerId === activePointer) pickColor(e); });
    canvas.addEventListener('pointerup', e => { if (e.pointerId === activePointer) { pickColor(e); activePointer = null; } });
    for (const name of ['pointercancel', 'lostpointercapture']) canvas.addEventListener(name, e => { if (activePointer === e.pointerId) activePointer = null; });
    const root = _('colorPalette'); root.replaceChildren();
    for (const hex of colors) {
        const button = element('button'); button.type = 'button'; button.style.backgroundColor = '#' + hex;
        button.setAttribute('aria-label', '#' + hex);
        button.addEventListener('click', () => selectColor([0,2,4].map(i => parseInt(hex.slice(i,i+2),16))));
        root.appendChild(button);
    }
}
