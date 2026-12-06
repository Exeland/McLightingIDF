/* Shared transport and page helpers. Keep all routes relative to the WEB root. */
'use strict';
let langJson = {};
const _ = id => document.getElementById(id);
const lang = key => Object.prototype.hasOwnProperty.call(langJson, key) && typeof langJson[key] === 'string' ? langJson[key] : key;
const bytes = text => new TextEncoder().encode(text).length;
function element(tag, text, cls) {
    const el = document.createElement(tag);
    if (text !== undefined) el.textContent = text;
    if (cls) el.className = cls;
    return el;
}
function showMessage(state, message) {
    const el = _('status');
    if (!el) return;
    el.dataset.state = state;
    el.textContent = message || lang(state);
}
function apiRequest(path, {method = 'GET', timeout = 8000, body = null} = {}) {
    return new Promise((resolve, reject) => {
        const xhr = new XMLHttpRequest();
        xhr.open(method, path, true);
        xhr.timeout = timeout;
        xhr.onload = () => {
            if (xhr.status >= 200 && xhr.status < 300) resolve(xhr.responseText);
            else reject(new Error('HTTP ' + xhr.status));
        };
        xhr.onerror = xhr.ontimeout = xhr.onabort = () => reject(new Error(lang('request_failed')));
        xhr.send(body);
    });
}
async function apiGetJson(path) {
    return JSON.parse(await apiRequest(path));
}
function commandUrl(command) {
    // HTTP_COMMAND_SIZE=96, including NUL. The server decodes percent escapes.
    if (typeof command !== 'string' || bytes(command) > 95 || /[\x00-\x1f\x7f]/.test(command)) throw new Error(lang('invalid_value'));
    return 'run?cmd=' + encodeURIComponent(command);
}
async function apiCommand(command, method = 'GET') {
    const answer = await apiRequest(commandUrl(command), {method});
    if (answer.trim() !== 'OK') throw new Error(lang('command_failed'));
}
function redirect(url) { window.location.href = url; }
function drawmenu() {
    const root = _('menuList');
    if (!root) return;
    const nav = element('nav'), list = element('ul', undefined, 'menu');
    for (const key of ['modes', 'wheel', 'settings', 'about']) {
        const li = element('li'), a = element('a', lang(key));
        a.href = key + '.html';
        if (document.body.dataset.page === key) a.setAttribute('aria-current', 'page');
        li.appendChild(a); list.appendChild(li);
    }
    const a = element('a', lang('logout'));
    a.href = 'login.html';
    a.addEventListener('click', event => { event.preventDefault(); logout(); });
    nav.appendChild(list); root.replaceChildren(nav);
    const slot = _('logoutSlot');
    if (slot) slot.replaceChildren(a);
}
async function loadLang() {
    showMessage('loading');
    try {
        const data = await apiGetJson('lang/default.lang');
        if (!data || !['ru', 'en'].includes(data.lang)) throw new Error('Invalid language');
        langJson = data;
        document.documentElement.lang = data.lang;
        for (const el of document.querySelectorAll('[data-translate]')) el.textContent = lang(el.dataset.translate);
        if (_('lgpsw')) _('lgpsw').placeholder = lang('password');
        drawmenu();
        if (typeof load === 'function' && await load() === false) return;
        showMessage('connected');
    } catch (_) {
        // Static English labels remain available. Do not fetch nonexistent lang routes.
        showMessage('disconnected', lang('request_failed') === 'request_failed' ? 'Unable to load device data. Reload the page.' : lang('request_failed'));
    }
}
function show_pswd(id, btn) {
    const input = _(id);
    input.type = input.type === 'password' ? 'text' : 'password';
    btn.textContent = lang(input.type === 'password' ? 'show' : 'hide');
}
let sessionBusy = false;
async function login() {
    if (sessionBusy) return;
    sessionBusy = true;
    const button = _('login_btn');
    if (button) button.disabled = true;
    try {
        showMessage('loading');
        await apiCommand('pswd ' + _('lgpsw').value, 'POST');
        redirect('index.html');
    } catch (_) { showMessage('disconnected', lang('login_failed')); }
    finally { sessionBusy = false; if (button) button.disabled = false; }
}
async function logout() {
    if (sessionBusy) return;
    sessionBusy = true;
    try { await apiCommand('logout', 'POST'); redirect('login.html'); }
    catch (_) { showMessage('disconnected', lang('logout_failed')); }
    finally { sessionBusy = false; }
}
function download_file(name, data) {
    const link = element('a');
    const url = URL.createObjectURL(new Blob([JSON.stringify(data, null, 2)], {type: 'application/json'}));
    link.href = url; link.download = name; link.hidden = true;
    document.body.appendChild(link); link.click(); link.remove();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
}
