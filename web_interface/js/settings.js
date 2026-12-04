'use strict';
const sections = ['auth', 'ap', 'nw', 'sys'];
const fieldIds = {auth:['pswd'], ap:['ssid','pswd'], nw:['enbl','ssid','pswd'], sys:['lang','led_cnt','led_order']};
const orderOptions = ['RGB','GBR','BRG','RBG','GRB','BGR'];
const own = (obj, key) => Object.prototype.hasOwnProperty.call(obj, key);
let schema = null, baseline = {}, draft = {}, settingsBusy = false, settingsReady = false, persistencePending = false;
const inputs = new Map();
function settingLabel(group, id) { return lang('setting_name_' + group + '_' + id); }
function isObject(value) { return value !== null && typeof value === 'object' && !Array.isArray(value); }
function checkValueType(group, id, value) {
    if (id === 'enbl') return typeof value === 'boolean';
    if (id === 'led_cnt') return Number.isInteger(value);
    if (id === 'lang') return ['ru','en'].includes(value);
    if (id === 'led_order') return orderOptions.includes(value);
    return typeof value === 'string';
}
function validateSetting(group, id, value) {
    const invalid = () => { throw new Error(settingLabel(group,id) + ': ' + lang('invalid_value')); };
    if (!checkValueType(group, id, value)) invalid();
    if (id === 'led_cnt' && (value < 1 || value > 384)) invalid();
    if (typeof value !== 'string') return;
    const n = bytes(value);
    if (/["\x00-\x1f\x7f]/.test(value)) invalid(); // Shell has no quote-escape syntax.
    if (id === 'ssid' && (n > 31 || (group === 'ap' && n === 0))) invalid();
    if (id === 'pswd' && (group === 'auth' ? n < 8 || n > 31 : n !== 0 && (n < 8 || n > 63))) invalid();
    // Reject malformed UTF-16 (encodeURIComponent would otherwise throw later).
    try { encodeURIComponent(value); } catch (_) { invalid(); }
}
function buildSettingCommand(group, id, value) {
    validateSetting(group,id,value);
    const command = 'set ' + group + '.' + id + ' ' + (typeof value === 'string' ? '"' + value + '"' : String(value));
    commandUrl(command); // validate full decoded length before sending anything.
    return command;
}
function validateSchema(data) {
    if (!isObject(data)) throw new Error(lang('invalid_response'));
    for (const group of sections) {
        if (!Array.isArray(data[group])) throw new Error(lang('invalid_response'));
        for (const id of fieldIds[group]) {
            if (data[group].filter(f => isObject(f) && f.id === id).length !== 1) throw new Error(lang('invalid_response'));
        }
    }
    return data;
}
function cloneSettings(data) { return JSON.parse(JSON.stringify(data)); }
function settingNotice(text) { _('settings_notice').textContent = text; }
function updateButtons() {
    for (const el of document.querySelectorAll('#settingsList input, #settingsList select, #settingsList button, #sett_btns button, #sett_btns input'))
        el.disabled = settingsBusy || (!settingsReady && el.id !== 'reload_settings');
}
function setBusy(value) { settingsBusy = value; updateButtons(); }
function drawSettings() {
    const root = _('settingsList'); root.replaceChildren(); inputs.clear();
    for (const group of sections) {
        const details = element('details', undefined, 'settings-section'); details.open = true; details.dataset.group = group;
        details.appendChild(element('summary', lang('setting_name_' + group)));
        for (const id of fieldIds[group]) {
            const row = element('div', undefined, 'setting-row'), label = element('label', settingLabel(group,id));
            const input = element(id === 'lang' || id === 'led_order' ? 'select' : 'input');
            input.id = group + '_' + id; label.htmlFor = input.id;
            if (input.tagName === 'SELECT') {
                const opts = id === 'lang' ? ['ru','en'] : orderOptions;
                for (const option of opts) { const opt = element('option', lang('setting_name_' + group + '_' + id + '_' + option)); opt.value = option; input.appendChild(opt); }
                input.value = draft[group][id];
            } else if (id === 'enbl') { input.type = 'checkbox'; input.setAttribute('role','switch'); input.checked = draft[group][id]; }
            else {
                input.type = id === 'pswd' ? 'password' : id === 'led_cnt' ? 'number' : 'text';
                input.value = draft[group][id];
                if (id === 'led_cnt') { input.min = '1'; input.max = '384'; input.step = '1'; }
                if (id === 'pswd') input.autocomplete = 'new-password';
                if (id === 'ssid') input.autocomplete = 'off';
            }
            input.addEventListener('input', () => {
                draft[group][id] = id === 'enbl' ? input.checked : id === 'led_cnt' ? input.valueAsNumber : input.value;
            });
            const controls = element('div', undefined, 'setting-control'); controls.appendChild(input);
            if (id === 'pswd') { const button = element('button', lang('show')); button.type = 'button'; button.addEventListener('click', () => show_pswd(input.id,button)); controls.appendChild(button); }
            row.append(label, controls, element('small', lang('setting_desc_' + group + '_' + id)));
            details.appendChild(row); inputs.set(group+'.'+id,input);
        }
        root.appendChild(details);
    }
    updateButtons();
}
function drawButtons() {
    const root = _('sett_btns'); root.replaceChildren();
    const file = element('input'); file.type = 'file'; file.accept = '.conf,.json'; file.id = 'import_settings';
    file.addEventListener('change', async () => {
        if (!file.files[0] || settingsBusy) return;
        setBusy(true);
        try {
            if (file.files[0].size > 16384) throw new Error(lang('invalid_file'));
            const imported = importSettings(JSON.parse(await file.files[0].text()));
            draft = imported.data; drawSettings(); settingNotice(lang('import_ready') + (imported.ignored ? ' ' + lang('ignored_fields') + ': ' + imported.ignored : ''));
        } catch (_) { settingNotice(lang('invalid_file')); }
        finally { file.value = ''; setBusy(false); }
    });
    root.appendChild(file);
    for (const [id,key,fn] of [
        ['save_settings','save',save],
        ['reload_settings','read_settings',() => { if (!settingsReady || confirm(lang('reload_confirm'))) load().catch(() => {}); }],
        ['load_settings_file','import_settings_label',() => file.click()],
        ['export_settings','export_settings_label',exportSettings], ['reset_device','reset',reset]
    ]) { const button = element('button', lang(key)); button.id = id; button.addEventListener('click',fn); root.appendChild(button); }
    updateButtons();
}
async function load() {
    if (settingsBusy) return;
    settingsReady = false; setBusy(true); drawButtons(); showMessage('loading');
    try {
        const nextSchema = validateSchema(await apiGetJson('sett_menu.json'));
        const next = {};
        for (const group of sections) {
            const data = await apiGetJson('sett_' + group + '.json');
            if (!isObject(data)) throw new Error(lang('invalid_response'));
            next[group] = {};
            for (const id of fieldIds[group]) {
                if (!own(data,id) || !checkValueType(group,id,data[id])) throw new Error(lang('invalid_response'));
                next[group][id] = data[id];
            }
        }
        schema = nextSchema; baseline = cloneSettings(next); draft = next; settingsReady = true;
        // Reload is a RAM snapshot, not evidence that a previous NVS save succeeded.
        drawSettings(); settingNotice(persistencePending ? lang('persistence_unknown') : ''); showMessage('connected');
        await loadMqtt();
    } catch (error) {
        _('settingsList').replaceChildren(); settingNotice(lang('settings_load_failed')); showMessage('disconnected'); throw error;
    } finally { setBusy(false); }
}

let mqttTimer;
async function loadMqtt() {
    const form = _('mqttForm');
    if (!form) return;
    const profile = _('mqttProfile'), status = _('mqttStatus');
    function render(data) {
        status.textContent = `${data.device_id} · ${lang('mqtt_' + data.status.toLowerCase())}` +
            (data.status === 'ERROR' && data.error ? ' · ' + lang('mqtt_reason_' + data.error) : '');
    }
    async function read(useActive) {
        const selected = profile.value;
        const data = await apiGetJson('mqtt.json' + (useActive ? '' : '?profile=' + selected));
        if (!useActive && profile.value !== selected) return;
        if (useActive) profile.value = data.profile;
        _('mqttEnabled').checked = data.enabled;
        _('mqttCustom').hidden = profile.value === 'rocket';
        _('mqttRocket').hidden = profile.value !== 'rocket';
        _('mqttHost').value = data.host;
        _('mqttPort').value = data.port;
        _('mqttTopic').value = data.base_topic;
        _('mqttUsername').value = data.username;
        _('mqttPassword').value = '';
        _('mqttPassword').placeholder = data.password_set ? '••••••' : '';
        _('mqttClear').checked = false;
        render(data);
    }
    function failed() { status.textContent = lang('request_failed'); }
    profile.onchange = () => read(false).catch(failed);
    form.onsubmit = async event => {
        event.preventDefault();
        const values = {enabled: _('mqttEnabled').checked, profile: profile.value, username: _('mqttUsername').value};
        if (profile.value === 'custom') Object.assign(values, {host: _('mqttHost').value, port: _('mqttPort').value, base_topic: _('mqttTopic').value});
        if (_('mqttClear').checked) values.password = '';
        else if (_('mqttPassword').value) values.password = _('mqttPassword').value;
        try {
            await apiRequest('mqtt.json', {method: 'POST', body: new URLSearchParams(values).toString()});
            await read(true);
        } catch (_) { failed(); }
    };
    await read(true).catch(failed);
    clearInterval(mqttTimer);
    mqttTimer = setInterval(() => {
        if (!document.hidden && _('mqttSection').open) apiGetJson('mqtt.json').then(render).catch(failed);
    }, 3000);
}
function importSettings(data) {
    if (!isObject(data)) throw new Error(lang('invalid_file'));
    const next = cloneSettings(draft); let count = 0, ignored = 0;
    for (const group of Object.keys(data)) {
        if (!sections.includes(group)) { ignored++; continue; }
        if (!Array.isArray(data[group])) throw new Error(lang('invalid_file'));
        const seen = new Set();
        for (const field of data[group]) {
            if (!isObject(field) || typeof field.id !== 'string' || !own(field,'val')) throw new Error(lang('invalid_file'));
            if (!fieldIds[group].includes(field.id)) { ignored++; continue; }
            if (seen.has(field.id)) throw new Error(lang('invalid_file'));
            seen.add(field.id); validateSetting(group,field.id,field.val); next[group][field.id] = field.val; count++;
        }
    }
    if (!count) throw new Error(lang('invalid_file'));
    return {data:next,ignored};
}
function exportSettings() {
    if (!settingsReady || settingsBusy || !confirm(lang('export_warning'))) return;
    try {
        const data = {};
        for (const group of sections) data[group] = fieldIds[group].map(id => {
            validateSetting(group,id,draft[group][id]);
            return {...schema[group].find(f => f.id === id), val:draft[group][id]};
        });
        download_file('settings.conf',data);
    } catch (error) { settingNotice(error.message); }
}
async function save() {
    if (!settingsReady || settingsBusy) return;
    let changes;
    try {
        changes = [];
        for (const group of sections) for (const id of fieldIds[group]) if (draft[group][id] !== baseline[group][id])
            changes.push({group,id,value:draft[group][id],command:buildSettingCommand(group,id,draft[group][id])});
        if (draft.nw.enbl && !draft.nw.ssid) throw new Error(lang('ssid_required'));
    } catch (error) { settingNotice(error.message); return; }
    if (!changes.length && !persistencePending) { settingNotice(lang('no_changes')); return; }
    setBusy(true); showMessage('loading'); let applied = 0;
    try {
        for (const change of changes) {
            // Even a lost response may mean a mutation happened on the device.
            persistencePending = true;
            await apiCommand(change.command);
            baseline[change.group][change.id] = change.value; applied++;
        }
        await apiCommand('save settings'); persistencePending = false;
        settingNotice(lang('settings_saved')); showMessage('connected');
    } catch (_) {
        settingNotice(lang('settings_partial') + ' ' + applied + '/' + changes.length + '. ' + lang('persistence_unknown'));
        showMessage('disconnected');
    } finally { setBusy(false); }
}
async function reset() {
    if (settingsBusy || !settingsReady || !confirm(lang('reset_confirm'))) return;
    setBusy(true);
    try { await apiCommand('reset'); settingNotice(lang('reset_requested')); }
    catch (_) { settingNotice(lang('reset_unknown')); }
    finally { setBusy(false); }
}
