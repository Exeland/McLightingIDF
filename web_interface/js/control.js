'use strict';
let devColor = [0, 0, 0], devSpeed = 0, devBrghtns = 0, devmode = 0;
let devLightOn = false;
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
        await apiCommand(command);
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
    if (!devLightOn || !Array.isArray(color) || color.length !== 3 || !color.every(byteValue)) return;
    devColor = color.slice(); queueCommand('color', 'setcolor ' + color.join(' '));
}
function setChannel(index, value) { const color = devColor.slice(); color[index] = Number(value); setColor(color); }
function setSpeed(value) { const n = Number(value); if (devLightOn && byteValue(n)) { devSpeed = n; queueCommand('speed', 'setspeed ' + n); } }
function setBrightness(value) { const n = Number(value); if (devLightOn && byteValue(n)) { devBrghtns = n; queueCommand('brightness', 'setbrghtns ' + n); } }
function set_mode(value) { if (devLightOn && Number.isInteger(value) && value >= 0 && value < modeLimit) { devmode = value; queueCommand('mode', 'setmode ' + value); } }
async function refreshValues(callback) {
    if (sending || polling || pendingCommands.size) return;
    polling = true;
    const startRevision = revision;
    try {
        const state = validateState(await apiGetJson('state.json'));
        if (revision !== startRevision) return;
        devColor = state.color.slice(); devSpeed = state.speed; devBrghtns = state.brghtns; devmode = state.mode;
        devLightOn = state.state === 'ON';
        const power = _('lightPower');
        power.disabled = !devLightOn && state.state !== 'OFF';
        power.checked = devLightOn;
        if (callback) callback();
        // A successful read reconciles optimistic local state. Keep an earlier
        // delivery warning visible rather than silently reporting command success.
        if (!controlError) showMessage('connected');
    } finally { polling = false; scheduleCommands(); }
}
function startStatePolling(callback) {
    setInterval(() => {
        if (!webSession.background()) return;
        refreshValues(callback).catch(() => showMessage('disconnected', lang('request_failed')));
    }, 3000);
}
