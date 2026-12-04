'use strict';
let devColor = [0, 0, 0], devSpeed = 0, devBrghtns = 0, devmode = 0;
const pendingCommands = new Map();
let sending = false, polling = false, sendTimer = null, lastSent = 0, revision = 0;
let controlError = false, modeLimit = 113;
const byteValue = value => Number.isInteger(value) && value >= 0 && value <= 255;
function validateState(state) {
    if (!state || !Array.isArray(state.color) || state.color.length !== 3 || !state.color.every(byteValue) ||
        !byteValue(state.speed) || !byteValue(state.brghtns) || !Number.isInteger(state.mode) || state.mode < 0 || state.mode >= modeLimit)
        throw new Error(lang('invalid_response'));
    return state;
}
function scheduleCommands() {
    if (sending || polling || sendTimer !== null || !pendingCommands.size) return;
    sendTimer = setTimeout(() => { sendTimer = null; drainCommands(); }, Math.max(0, 80 - (Date.now() - lastSent)));
}
async function drainCommands() {
    if (sending || polling || !pendingCommands.size) return;
    const [key, command] = pendingCommands.entries().next().value;
    pendingCommands.delete(key); sending = true; lastSent = Date.now();
    try {
        if (key === 'power') await apiRequest('control.json', {method: 'POST', body: JSON.stringify({state: command})});
        else await apiCommand(command);
        if (!controlError) showMessage('connected');
    } catch (_) {
        // Delivery can be ambiguous. Never retry a failed request automatically.
        controlError = true;
        showMessage('disconnected', lang('control_failed'));
    } finally { sending = false; scheduleCommands(); }
}
function queueCommand(key, command) {
    revision++;
    pendingCommands.set(key, command);
    scheduleCommands();
}
function setColor(color) {
    if (!Array.isArray(color) || color.length !== 3 || !color.every(byteValue)) return;
    devColor = color.slice(); queueCommand('color', 'setcolor ' + color.join(' '));
}
function setChannel(index, value) { const color = devColor.slice(); color[index] = Number(value); setColor(color); }
function setSpeed(value) { const n = Number(value); if (byteValue(n)) { devSpeed = n; queueCommand('speed', 'setspeed ' + n); } }
function setBrightness(value) { const n = Number(value); if (byteValue(n)) { devBrghtns = n; queueCommand('brightness', 'setbrghtns ' + n); } }
function set_mode(value) { if (Number.isInteger(value) && value >= 0 && value < modeLimit) { devmode = value; queueCommand('mode', 'setmode ' + value); } }
async function refreshValues(callback) {
    if (sending || polling || pendingCommands.size) return;
    polling = true;
    const startRevision = revision;
    try {
        const state = validateState(await apiGetJson('state.json'));
        if (revision !== startRevision) return;
        devColor = state.color.slice(); devSpeed = state.speed; devBrghtns = state.brghtns; devmode = state.mode;
        const power = _('lightPower');
        if (power && (state.state === 'ON' || state.state === 'OFF')) {
            power.checked = state.state === 'ON';
            power.disabled = false;
            power.onchange = () => queueCommand('power', power.checked ? 'ON' : 'OFF');
        }
        if (callback) callback();
        // A successful read reconciles optimistic local state. Keep an earlier
        // delivery warning visible rather than silently reporting command success.
        if (!controlError) showMessage('connected');
    } finally { polling = false; scheduleCommands(); }
}
function startStatePolling(callback) {
    setInterval(() => {
        if (document.hidden) return;
        refreshValues(callback).catch(() => showMessage('disconnected', lang('request_failed')));
    }, 3000);
}
