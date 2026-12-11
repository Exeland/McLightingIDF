/* Shared transport and page helpers. Keep all routes relative to the WEB root. */
'use strict';

{
    const tokens = navigator.userAgent.split(/\s+/);
    document.documentElement.classList.toggle('app-mode', tokens.includes('McLightingApp/1'));
}
let langJson = {};
// Inline brand icon avoids adding a resource route to the embedded HTTP server.
const brandIcon = document.createElement('link');
brandIcon.rel = 'icon'; brandIcon.type = 'image/svg+xml';
brandIcon.href = 'data:image/svg+xml;base64,PHN2ZyB4bWxucz0iaHR0cDovL3d3dy53My5vcmcvMjAwMC9zdmciIHZpZXdCb3g9IjU4MCAwIDYxNSA2MTUiPjxwYXRoIGQ9Ik04NDIsNDM2IEw4NDIsNDM5IEw4NDUsNDQ1IEw4NjUsNDY5IEw4ODQsNDc2IEw4OTEsNDc2IEw5MTAsNDY5IEw5MjAsNDU4IEw5MzMsNDM5IEw5MzMsNDM2IEw5MzAsNDMwIEw5MjEsNDI1IEw4NTQsNDI1IEw4NDUsNDMwIFogTTEwMTYsNDA0IEw5NzMsNDUwIEw5MzIsNTA1IEw4ODgsNTI5IEw4NzgsNTI1IEw4NDIsNTA1IEw4MDMsNDUzIEw3NTcsNDA1IEw4MTIsNTE2IEw4MTksNTIyIEw4MjgsNTI3IEw4ODYsNTY4IEw4ODgsNTY4IEw5NjEsNTE3IEwxMDA0LDQzMSBaIE0xMDQxLDI2OCBMOTMwLDMxNyBMOTE5LDM3MCBMOTQyLDM0MSBMOTQ5LDMzNCBMOTk3LDMxNSBMMTAwOCwzMDIgWiBNNzM0LDI2OCBMNzc5LDMxNiBMODI2LDMzNCBMODU1LDM3MCBMODQ0LDMxNyBaIE02MDAsMzIzIEw2MDAsMzI1IEw2NTAsMzYzIEw2OTgsNDEyIEw3ODIsNDg5IEw3NzUsNDc1IEw3NDYsNDI3IEw2OTksMzU4IEw3MDAsMzU2IEw3MzIsMzUwIEw2NzAsMzE3IEw2NTQsMzA3IEw2NzgsMjc4IEw3NDgsMjAxIEw3MTcsMjA4IEw3MTMsMjEwIEw3MDksMjEwIEw3MDUsMjEyIEw2OTcsMjEzIEw2OTUsMjExIEw2OTAsMTk2IEw2OTIsMTg4IEw3MjcsOTkgTDcyOSw5NyBMODExLDE3MiBMOTYzLDE3MiBMMTA0NCw5NyBMMTA0NywxMDEgTDEwNTUsMTIzIEwxMDY1LDE0NSBMMTA4NCwxOTUgTDEwNzcsMjEzIEwxMDM4LDIwNCBMMTAyNiwyMDAgTDEwMjYsMjAxIEwxMDkyLDI3MyBMMTEyMSwzMDcgTDEwNjMsMzQwIEwxMDQzLDM1MCBMMTA3NCwzNTYgTDEwNzUsMzU4IEwxMDMzLDQxOSBMOTkwLDQ5MCBMMTA3OCw0MTAgTDExMjUsMzYyIEwxMTc0LDMyNCBMMTExMywyNDAgTDExMTksMjI1IEwxMTMzLDE5OCBMMTEzMywxOTQgTDEwNjcsMzggTDk0NiwxNDQgTDgzMCwxNDQgTDc1OSw4NCBMNzA3LDM4IEw2OTEsNzggTDY3MSwxMjMgTDY2NywxMzUgTDY0MCwxOTYgTDY2MSwyNDAgWiIgZmlsbD0iIzBCMkQ0RCIgZmlsbC1ydWxlPSJldmVub2RkIiAvPjwvc3ZnPg==';
document.head.appendChild(brandIcon);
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
function apiRequest(path, {method = 'GET', timeout = 8000, body = null, responseType = '', headers = {}, signal} = {}) {
    return new Promise((resolve, reject) => {
        const xhr = new XMLHttpRequest();
        xhr.open(method, path, true);
        xhr.timeout = timeout;
        xhr.responseType = responseType;
        for (const [name, value] of Object.entries(headers)) xhr.setRequestHeader(name, value);
        const abort = () => xhr.abort();
        if (signal?.aborted) { reject(new Error(lang('request_failed'))); return; }
        if (signal) signal.addEventListener('abort', abort, {once:true});
        xhr.onloadend = () => signal?.removeEventListener('abort', abort);
        xhr.onload = () => {
            const response = responseType ? xhr.response : xhr.responseText;
            if (xhr.status >= 200 && xhr.status < 300) resolve(response);
            else reject(Object.assign(new Error('HTTP ' + xhr.status), {status:xhr.status, response}));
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
    for (const key of ['modes', 'settings', 'about']) {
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
