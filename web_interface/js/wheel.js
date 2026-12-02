'use strict';
let canvas, context, activePointer = null;
const colors = ['FF0000','FF8000','FFFF00','80FF00','00FF00','00FF80','00FFFF','0080FF','0000FF','8000FF','FF00FF','FF0080','FFFFFF'];
function updateColorForm() {
    const hex = '#' + devColor.map(v => v.toString(16).padStart(2, '0')).join('').toUpperCase();
    const el = _('sel_color'); el.style.backgroundColor = hex;
    el.style.color = devColor[0] * .299 + devColor[1] * .587 + devColor[2] * .114 > 140 ? '#000' : '#fff';
    el.textContent = hex;
}
function selectColor(color) { setColor(color); updateColorForm(); }
function pickColor(event) {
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
    context.beginPath(); context.arc(x, y, canvas.width / 5.5, 0, 2 * Math.PI); context.fillStyle = 'white'; context.fill();
    canvas.addEventListener('pointerdown', e => {
        if (activePointer !== null || e.button !== 0) return;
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
async function load() { await refreshValues(); drawWheel(); updateColorForm(); startStatePolling(updateColorForm); }
