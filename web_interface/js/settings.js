'use strict';

const own = (obj, key) => Object.prototype.hasOwnProperty.call(obj, key);
const isObject = value => value !== null && typeof value === 'object' && !Array.isArray(value);
const identifier = value => typeof value === 'string' && /^[a-z][a-z0-9_]*$/.test(value) && value !== 'constructor' && value !== 'prototype';
const route = value => typeof value === 'string' && /^[a-z][a-z0-9_]*\.json$/.test(value);
const editable = field => field.html === 'sel' || field.html === 'inpt';
const matches = (condition, values) => !condition || Object.entries(condition).every(([key, value]) => values[key] === value);
const available = (field, values) => matches(field.visibleIf, values) && matches(field.enabledIf, values);
let schema, sections = [], settingsBusy = false, settingsReady = false;
let generation = 0, pollTimer, pollInFlight = false;
const rows = new Map();
const settingsViews = new Map([['led_map', 'ledmap.html']]), openGroups = new Map();
const menuEntry = entry => typeof entry === 'string' ? {section:entry, id:entry} : entry;

function fieldValid(field, value, values = {}, present = false, allowEmpty = false) {
    if (field.html === 'sel') return field.opt.includes(value);
    if (field.type === 'chbx') return typeof value === 'boolean';
    if (field.type === 'num') return Number.isInteger(value) && value >= field.min && value <= field.max &&
        (value - field.min) % field.step === 0;
    if (typeof value !== 'string' || /[\x00-\x1f\x7f]/.test(value)) return false;
    try { encodeURIComponent(value); } catch (_) { return false; }
    if (!value) return allowEmpty || present || !(field.required || (field.requiredIf && matches(field.requiredIf, values)));
    const size = bytes(value);
    return size >= (field.minBytes ?? 0) && size <= (field.maxBytes ?? Infinity) &&
        (!field.exclude || !Array.from(value).some(char => field.exclude.includes(char))) &&
        (!field.pattern || new RegExp('^(?:' + field.pattern + ')$').test(value));
}

function validateSchema(data) {
    const invalid = () => { throw new Error(lang('invalid_response')); };
    if (!isObject(data) || !Array.isArray(data.menu) || data.menu.length !== 1 ||
        data.menu[0]?.html !== 'menu' || !Array.isArray(data.menu[0].val) ||
        !data.menu[0].val.length || !isObject(data.commands)) invalid();
    if (data.meta === undefined) data.meta = {};
    if (!isObject(data.meta)) invalid();
    const menu = data.menu[0].val.map(menuEntry);
    const groups = new Set(), displayed = new Set();
    for (const entry of menu) {
        if (!isObject(entry) || !identifier(entry.id) || groups.has(entry.id)) invalid();
        groups.add(entry.id);
        if (entry.view) {
            if (entry.section || !settingsViews.has(entry.view) || typeof entry.label !== 'string' ||
                (entry.description !== undefined && typeof entry.description !== 'string')) invalid();
            continue;
        }
        if (!identifier(entry.section) || !Array.isArray(data[entry.section]) ||
            (entry.fields !== undefined && !Array.isArray(entry.fields))) invalid();
        for (const id of entry.fields ?? data[entry.section].map(field => field?.id)) {
            const key = entry.section + '.' + id;
            if (!data[entry.section].some(field => field?.id === id) || displayed.has(key)) invalid();
            displayed.add(key);
        }
    }
    const order = [...new Set(menu.filter(entry => entry.section).map(entry => entry.section))];
    if (typeof data.commands.reset !== 'string') invalid();
    commandUrl(data.commands.reset);
    for (const id of order) {
        if (!identifier(id) || !own(data,id) || !Array.isArray(data[id]) || !data[id].length) invalid();
        const fields = data[id], meta = own(data.meta,id) ? data.meta[id] : {};
        if (!isObject(meta) || (meta.load !== undefined && !isObject(meta.load)) ||
            (meta.save !== undefined && !isObject(meta.save))) invalid();
        const url = 'sett_' + id + '.json';
        meta.load = {url,...meta.load};
        meta.save = {url,transport:'form',include:[],...meta.save};
        data.meta[id] = meta;
        if (!route(meta.load.url) || meta.save.transport !== 'form' ||
            !route(meta.save.url) || !Array.isArray(meta.save.include)) invalid();
        if (meta.poll !== undefined && (!Number.isInteger(meta.poll) || meta.poll < 1000)) invalid();
        const names = new Map();
        for (const field of fields) {
            if (!isObject(field) || !identifier(field.id) || names.has(field.id) ||
                !['inpt','sel','value','note','link'].includes(field.html) || typeof field.label !== 'string') invalid();
            names.set(field.id, field);
            if (field.html === 'inpt' && !['txt','pswd','num','chbx'].includes(field.type)) invalid();
            if (field.html === 'sel' && (!Array.isArray(field.opt) || !field.opt.length ||
                new Set(field.opt).size !== field.opt.length || field.opt.some(value => typeof value !== 'string'))) invalid();
            if (field.type === 'num' && (![field.min,field.max,field.step].every(Number.isInteger) ||
                field.min > field.max || field.step <= 0)) invalid();
            for (const limit of ['minBytes','maxBytes']) {
                if (field[limit] !== undefined && (!Number.isInteger(field[limit]) || field[limit] < 0)) invalid();
            }
            if ((field.minBytes ?? 0) > (field.maxBytes ?? Infinity)) invalid();
            if (field.pattern !== undefined && (typeof field.pattern !== 'string' || field.pattern.length > 128)) invalid();
            if (field.pattern) new RegExp('^(?:' + field.pattern + ')$');
            if (field.exclude !== undefined && typeof field.exclude !== 'string') invalid();
            if (field.html === 'link' && (typeof field.href !== 'string' || !/^https:\/\/[^\s]+$/.test(field.href))) invalid();
            if (field.html === 'value' && field.source !== undefined && !identifier(field.source)) invalid();
            if (field.scoped && !meta.variant) invalid();
            if (field.writeOnly && (field.type !== 'pswd' || !field.secret || !identifier(field.present))) invalid();
            if (field.clearLabel !== undefined && (!field.writeOnly ||
                typeof field.clearLabel !== 'string' || !field.clearLabel)) invalid();
        }
        for (const field of fields) for (const rule of ['visibleIf','enabledIf','requiredIf']) {
            if (field[rule] === undefined) continue;
            if (!isObject(field[rule]) || !Object.keys(field[rule]).length) invalid();
            for (const [key,value] of Object.entries(field[rule])) {
                const dependency = names.get(key);
                if (!dependency && rule === 'requiredIf' && typeof value === 'boolean' &&
                    fields.some(item => item.writeOnly && item.present === key)) continue;
                if (!dependency || !editable(dependency) || dependency.writeOnly ||
                    !fieldValid(dependency,value,{},false,true)) invalid();
            }
        }
        if (meta.variant && (names.get(meta.variant.field)?.html !== 'sel' ||
            names.get(meta.variant.field).scoped || !identifier(meta.variant.query))) invalid();
        if (meta.save.include.some(key => !names.has(key) || !editable(names.get(key)))) invalid();
    }
    return data;
}

function sectionValues(section, variant = section.selected) {
    const values = {...section.draft, ...section.variants.get(variant)?.draft};
    if (section.meta.variant) values[section.meta.variant.field] = variant;
    return values;
}
function fieldState(section, field, variant = section.selected) {
    return field.scoped ? section.variants.get(variant) : section;
}
function makeState() {
    return {baseline:Object.create(null), draft:Object.create(null), present:Object.create(null)};
}
function readValues(section, response, variant, scopedOnly) {
    if (!isObject(response)) throw new Error(lang('invalid_response'));
    const values = {...response};
    if (section.meta.variant) values[section.meta.variant.field] = variant;
    for (const field of section.fields.filter(editable)) {
        if (scopedOnly && !field.scoped) continue;
        if (field.scoped && !appliesToVariant(section,field,variant)) continue;
        const state = fieldState(section, field, variant);
        if (field.writeOnly) {
            if (typeof response[field.present] !== 'boolean') throw new Error(lang('invalid_response'));
            state.present[field.id] = response[field.present];
            continue;
        }
        // An inactive profile can still be unconfigured.
        if (!fieldValid(field, values[field.id], values, false, scopedOnly)) throw new Error(lang('invalid_response'));
        state.baseline[field.id] = state.draft[field.id] = values[field.id];
    }
}
function readStatus(section, response) {
    if (!isObject(response)) throw new Error(lang('invalid_response'));
    const status = Object.create(null);
    for (const field of section.fields.filter(field => field.html === 'value')) {
        const value = response[field.source ?? field.id];
        if (!['string','number','boolean'].includes(typeof value)) throw new Error(lang('invalid_response'));
        status[field.id] = value;
    }
    section.status = status;
}
function appliesToVariant(section, field, variant) {
    const option = field.visibleIf?.[section.meta.variant.field];
    return option === undefined || option === variant;
}
async function loadSection({id,meta,fields}) {
    const section = {...makeState(), id, meta, fields, variants:new Map()};
    const response = await apiGetJson(meta.load.url);
    readStatus(section,response);
    if (!meta.variant) {
        readValues(section,response,undefined,false);
        return section;
    }
    const selector = section.fields.find(field => field.id === meta.variant.field);
    const selected = response[selector.id];
    if (!selector.opt.includes(selected)) throw new Error(lang('invalid_response'));
    section.selected = selected;
    for (const option of selector.opt) section.variants.set(option,makeState());
    readValues(section,response,selected,false);
    for (const option of selector.opt) if (option !== selected) {
        const query = new URLSearchParams({[meta.variant.query]:option});
        readValues(section,await apiGetJson(meta.load.url + '?' + query),option,true);
    }
    return section;
}

// Hydrate a fresh state. A reload replaces the section objects, so a late
// completion cannot publish data into the next menu.
function ensureSection(section) {
    if (section.loaded) return Promise.resolve();
    if (section.pending) return section.pending;
    section.failed = false;
    section.pending = loadSection(section).then(data => {
        if (sections.includes(section)) Object.assign(section,data,{loaded:true});
    }).catch(error => {
        section.failed = true;
        throw error;
    }).finally(() => {
        section.pending = null;
        if (sections.includes(section)) {
            for (const render of section.renderers) render();
            updateControls();
        }
    });
    for (const render of section.renderers) render();
    return section.pending;
}

function settingNotice(text) { _('settings_notice').textContent = text; }
function updateControls() {
    for (const {section,field,row,controls} of rows.values()) {
        const values = sectionValues(section);
        row.hidden = !matches(field.visibleIf,values);
        for (const control of controls) control.disabled = settingsBusy || !matches(field.enabledIf,values);
    }
    for (const control of document.querySelectorAll('#sett_btns button, #sett_btns input'))
        control.disabled = settingsBusy || (!settingsReady && control.id !== 'reload_settings');
}
function setBusy(value) {
    if (value) generation++;
    settingsBusy = value;
    updateControls();
}
function updateStatus(section) {
    for (const field of section.fields.filter(field => field.html === 'value')) {
        const item = rows.get(section.id + '.' + field.id);
        const value = section.status[field.id];
        if (item) item.output.textContent = value === '' ? '' :
            field.valueLabelPrefix ? lang(field.valueLabelPrefix + String(value).toLowerCase()) : String(value);
    }
}
function drawSettings() {
    const root = _('settingsList'); root.replaceChildren(); rows.clear();
    for (const section of sections) section.renderers = [];
    for (const entry of schema.menu[0].val.map(menuEntry)) {
        if (entry.view) {
            const button = element('a', undefined, 'button settings-view-link');
            button.href = settingsViews.get(entry.view); button.dataset.group = entry.id;
            button.appendChild(element('strong', lang(entry.label)));
            if (entry.description) button.appendChild(element('small', lang(entry.description)));
            button.addEventListener('click', event => {
                if (settingsBusy) event.preventDefault();
            });
            root.appendChild(button);
            continue;
        }
        const section = sections.find(item => item.id === entry.section);
        const details = element('details', undefined, 'settings-section');
        details.open = openGroups.get(entry.id) ?? entry.open ?? true; details.dataset.group = entry.id;
        const request = () => ensureSection(section).catch(() => {}); // inline retry below
        let opened = details.open;
        details.addEventListener('toggle', () => {
            if (!sections.includes(section) || details.isConnected === false) return;
            if (opened === details.open) return;
            opened = details.open;
            openGroups.set(entry.id, details.open);
            if (details.open) request();
        });
        details.appendChild(element('summary',lang(entry.label ?? section.meta.label ?? 'setting_name_' + section.id)));
        root.appendChild(details);
        const render = () => {
            const summary = details.firstChild;
            details.replaceChildren();
            details.appendChild(summary);
            if (section.loaded) {
                drawFields(section,entry,details);
                updateStatus(section);
            } else if (section.failed) {
                const retry = element('button',lang('settings_retry'));
                retry.type = 'button';
                retry.addEventListener('click',request);
                details.appendChild(retry);
            } else if (section.pending) details.appendChild(element('small',lang('loading')));
        };
        section.renderers.push(render);
        render();
        if (details.open && !section.failed) request();
    }
    updateControls();
}

function drawFields(section, entry, details) {
    for (const field of section.fields.filter(field => !entry.fields || entry.fields.includes(field.id))) {
        const row = element('div', undefined, 'setting-row');
        const control = element('div', undefined, 'setting-control');
        const label = element(editable(field) ? 'label' : 'span',lang(field.label));
        const controls = [], item = {section,field,row,controls};
        if (editable(field)) {
            const input = element(field.html === 'sel' ? 'select' : 'input');
            const state = fieldState(section,field);
            const value = state.draft[field.id];
            input.id = section.id + '_' + field.id; label.htmlFor = input.id;
            if (field.html === 'sel') {
                for (const option of field.opt) {
                    const optionLabel = field.optionLabelPrefix ? lang(field.optionLabelPrefix + option) : option;
                    const el = element('option',optionLabel); el.value = option; input.appendChild(el);
                }
            } else {
                input.type = {txt:'text',pswd:'password',num:'number',chbx:'checkbox'}[field.type];
                if (field.type === 'num') for (const attr of ['min','max','step']) input[attr] = String(field[attr]);
                if (field.type === 'chbx') input.setAttribute('role','switch');
                input.autocomplete = field.type === 'pswd' ? 'new-password' : 'off';
            }
            if (field.type === 'chbx') input.checked = value;
            else input.value = field.type === 'num' && !Number.isFinite(value) ? '' : (value ?? '');
            if (field.writeOnly && state.present[field.id]) input.placeholder = '••••••';
            input.addEventListener('input', () => {
                let next = field.type === 'chbx' ? input.checked : field.type === 'num' ? input.valueAsNumber : input.value;
                if (field.writeOnly && next === '') next = undefined;
                state.draft[field.id] = next;
                if (item.clear) item.clear.checked = false;
                if (section.meta.variant?.field === field.id) {
                    section.selected = next; drawSettings();
                } else updateControls();
            });
            control.appendChild(input); controls.push(input);
            if (field.type === 'pswd') {
                const button = element('button',lang('show'));
                button.type = 'button'; button.setAttribute('aria-label',lang('show'));
                button.addEventListener('click',() => show_pswd(input.id,button));
                control.appendChild(button); controls.push(button);
            }
            if (field.clearLabel) {
                const clear = element('input'); clear.type = 'checkbox'; clear.checked = state.draft[field.id] === '';
                const caption = element('label',lang(field.clearLabel));
                clear.id = input.id + '_clear'; caption.htmlFor = clear.id;
                clear.addEventListener('change',() => {
                    state.draft[field.id] = clear.checked ? '' : undefined;
                    input.value = '';
                });
                const clearRow = element('div',undefined,'setting-clear');
                clearRow.append(caption,clear); item.clear = clear;
                controls.push(clear); row.append(label,control,clearRow);
            }
        } else if (field.html === 'value') {
            item.output = element('output');
            if (field.live) item.output.setAttribute('aria-live','polite');
            control.appendChild(item.output);
        } else if (field.html === 'link') {
            const link = element('a',lang(field.label)); link.href = field.href; row.appendChild(link);
        } else row.appendChild(element('small',lang(field.label)));
        if (!row.firstChild) row.append(label,control);
        if (field.description) row.appendChild(element('small',lang(field.description)));
        rows.set(section.id + '.' + field.id,item); details.appendChild(row);
    }
}

function showFailure(error) {
    if (error?.message === lang('invalid_response')) showMessage('disconnected',error.message);
    else showMessage('disconnected',/^HTTP \d{3}$/.test(error?.message)
        ? lang('request_failed') + ' (' + error.message + ')' : lang('request_failed'));
}
function startPolling() {
    clearTimeout(pollTimer);
    const active = sections.filter(section => section.meta.poll);
    if (!active.length) return;
    const interval = Math.min(...active.map(section => section.meta.poll));
    async function schedule() {
        const revision = generation;
        if (!settingsBusy && webSession.background() && !pollInFlight) {
            pollInFlight = true;
            try {
                for (const section of active) {
                    if (!section.loaded) continue;
                    if (revision !== generation) break;
                    if (Date.now() < (section.nextPoll ?? 0)) continue;
                    section.nextPoll = Date.now() + section.meta.poll;
                    const response = await apiGetJson(section.meta.load.url);
                    if (revision !== generation) break;
                    readStatus(section,response); updateStatus(section);
                    if (section.pollFailed) showMessage('connected');
                    section.pollFailed = false;
                }
            } catch (error) {
                if (revision === generation) {
                    for (const section of active) section.pollFailed = true;
                    showFailure(error);
                }
            } finally { pollInFlight = false; }
        }
        if (active.every(section => sections.includes(section))) pollTimer = setTimeout(schedule,interval);
    }
    pollTimer = setTimeout(schedule,interval);
}

function changesFor(section, variant = section.selected, scopedOnly = false) {
    if (!section.loaded) return [];
    const values = sectionValues(section,variant);
    return section.fields.filter(field => {
        if (!editable(field) || (scopedOnly && !field.scoped) || !available(field,values)) return false;
        const state = fieldState(section,field,variant);
        return state.draft[field.id] !== state.baseline[field.id];
    });
}
function pendingOtherProfiles() {
    return sections.some(section => [...section.variants.keys()].some(option =>
        option !== section.selected && changesFor(section,option,true).length));
}
function hasChanges() {
    return pendingOtherProfiles() || sections.some(section => changesFor(section).length);
}
function validateConfiguration(section) {
    const values = sectionValues(section);
    for (const field of section.fields.filter(field => field.writeOnly)) {
        const state = fieldState(section,field);
        const draftValue = values[field.id];
        values[field.present] = draftValue === undefined ? state.present[field.id] : Boolean(draftValue);
    }
    for (const field of section.fields.filter(editable)) {
        if (!available(field,values)) continue;
        const state = fieldState(section,field);
        const value = field.writeOnly ? (values[field.id] ?? '') : values[field.id];
        const present = field.writeOnly && values[field.id] === undefined && state.present[field.id];
        if (!fieldValid(field,value,values,present)) throw new Error(lang(field.label) + ': ' + lang('invalid_value'));
    }
}

async function save() {
    if (!settingsReady || settingsBusy) return;
    let operations;
    try {
        operations = sections.flatMap(section => {
            const changed = changesFor(section);
            if (!changed.length) return [];
            validateConfiguration(section);
            const values = sectionValues(section);
            const keys = new Set([...section.meta.save.include,...changed.map(field => field.id)]);
            const form = new URLSearchParams();
            for (const key of keys) if (values[key] !== undefined) form.set(key,values[key]);
            return [{section,fields:changed,form}];
        });
    } catch (error) { settingNotice(error.message); return; }
    const pending = () => pendingOtherProfiles() ? ' ' + lang('settings_profile_pending') : '';
    if (!operations.length) { settingNotice(lang('no_changes') + pending()); return; }
    setBusy(true); showMessage('loading'); let applied = 0;
    try {
        for (const operation of operations) {
            const {section,fields,form} = operation;
            const answer = await apiRequest(section.meta.save.url,{method:'POST',body:form.toString()});
            if (answer.trim() !== 'OK') throw new Error(lang('invalid_response'));
            if (section.meta.variant) for (const field of section.fields) {
                if (field.html === 'value' && field.source === section.meta.variant.field)
                    section.status[field.id] = section.selected;
            }
            for (const field of fields) {
                const state = fieldState(section,field);
                if (field.writeOnly) {
                    state.present[field.id] = Boolean(state.draft[field.id]);
                    delete state.draft[field.id];
                } else state.baseline[field.id] = state.draft[field.id];
            }
            applied++;
        }
        settingNotice(lang('settings_saved') + pending()); showMessage('connected');
    } catch (error) {
        settingNotice(lang('settings_partial') + ' ' + applied + '/' + operations.length + '. ' + lang('persistence_unknown'));
        showFailure(error);
    } finally { drawSettings(); setBusy(false); }
}

async function importSettings(data) {
    if (!isObject(data)) throw new Error(lang('invalid_file'));
    if (own(data,'_variants') && !isObject(data._variants)) throw new Error(lang('invalid_file'));
    for (const section of sections) {
        if (own(data,section.id) || (section.meta.variant && own(data._variants ?? {},section.id))) {
            try { await ensureSection(section); }
            catch (_) { throw new Error(lang('settings_incomplete')); }
        }
    }
    const assignments = [];
    const common = new Map();
    let ignored = 0;
    function parse(section, fields, variant) {
        if (!Array.isArray(fields)) throw new Error(lang('invalid_file'));
        const seen = new Set();
        for (const entry of fields) {
            if (!isObject(entry) || !identifier(entry.id) || !own(entry,'val') || seen.has(entry.id)) throw new Error(lang('invalid_file'));
            seen.add(entry.id);
            const field = section.fields.find(item => item.id === entry.id);
            if (!field || !editable(field) || (field.scoped && !appliesToVariant(section,field,variant))) {
                ignored++; continue;
            }
            if (!fieldValid(field,entry.val,{},false,true)) throw new Error(lang('invalid_file'));
            // Legacy _variants can repeat fields now stored only once.
            if (!field.scoped && section.meta.variant) {
                if (common.has(field)) {
                    if (common.get(field) !== entry.val) throw new Error(lang('settings_conflict'));
                    continue;
                }
                common.set(field,entry.val);
            }
            assignments.push({section,field,variant,value:entry.val});
        }
    }
    for (const [id,fields] of Object.entries(data)) {
        if (id === '_variants') continue;
        const section = sections.find(item => item.id === id);
        if (!section) { ignored++; continue; }
        const requested = Array.isArray(fields) && fields.find(field => field?.id === section.meta.variant?.field)?.val;
        const variant = requested ?? section.selected;
        if (section.meta.variant && !section.variants.has(variant)) throw new Error(lang('invalid_file'));
        parse(section,fields,variant);
    }
    if (own(data,'_variants')) {
        for (const [id,variants] of Object.entries(data._variants)) {
            const section = sections.find(item => item.id === id && item.meta.variant);
            if (!section) { ignored++; continue; }
            if (!isObject(variants)) throw new Error(lang('invalid_file'));
            for (const [variant,fields] of Object.entries(variants)) {
                if (!section.variants.has(variant)) { ignored++; continue; }
                parse(section,fields,variant);
            }
        }
    }
    if (!assignments.length) throw new Error(lang('invalid_file'));
    for (const {section,field,variant,value} of assignments) {
        fieldState(section,field,variant).draft[field.id] = value;
        if (section.meta.variant?.field === field.id) section.selected = value;
    }
    return ignored;
}
async function exportSettings() {
    if (!settingsReady || settingsBusy || !confirm(lang('settings_export_confirm'))) return;
    setBusy(true);
    try {
        for (const section of sections) await ensureSection(section);
        download_file('settings.conf',exportData());
        settingNotice('');
    } catch (_) { settingNotice(lang('settings_incomplete')); }
    finally { setBusy(false); }
}
function exportData() {
    const data = Object.create(null), variants = Object.create(null);
    function entries(section, variant, scopedOnly) {
        const values = sectionValues(section,variant);
        return section.fields.filter(field => editable(field) && !field.secret && field.type !== 'pswd' &&
            (!scopedOnly || field.scoped) && available(field,values))
            .map(field => {
                const val = values[field.id];
                if (!fieldValid(field,val,{},false,true)) throw new Error(lang('invalid_value'));
                return {id:field.id,val};
            });
    }
    for (const section of sections) {
        data[section.id] = entries(section,section.selected,false);
        if (section.meta.variant) variants[section.id] = Object.fromEntries([...section.variants.keys()]
            .filter(variant => variant !== section.selected).map(variant => [variant,entries(section,variant,true)]));
    }
    if (Object.keys(variants).length) data._variants = variants;
    return data;
}

function drawButtons() {
    const root = _('sett_btns'); root.replaceChildren();
    const file = element('input'); file.type = 'file'; file.accept = '.conf,.json'; file.id = 'import_settings';
    file.addEventListener('change',async () => {
        if (!file.files[0] || settingsBusy) return;
        setBusy(true);
        try {
            if (file.files[0].size > 16384) throw new Error(lang('invalid_file'));
            const ignored = await importSettings(JSON.parse(await file.files[0].text()));
            drawSettings();
            settingNotice(lang('import_ready') + (ignored ? ' ' + lang('ignored_fields') + ': ' + ignored : ''));
        } catch (error) {
            settingNotice([lang('settings_conflict'),lang('settings_incomplete')].includes(error.message)
                ? error.message : lang('invalid_file'));
        }
        finally { file.value = ''; setBusy(false); }
    });
    root.appendChild(file);
    for (const [id,key,action] of [
        ['save_settings','save',save],
        ['reload_settings','read_settings',() => { if (!hasChanges() || confirm(lang('reload_confirm'))) load().catch(() => {}); }],
        ['load_settings_file','import_settings_label',() => file.click()],
        ['export_settings','export_settings_label',exportSettings], ['reset_device','reset',reset]
    ]) {
        const button = element('button',lang(key)); button.id = id; button.type = 'button';
        button.addEventListener('click',action); root.appendChild(button);
    }
    updateControls();
}
async function load() {
    if (settingsBusy) return;
    setBusy(true); drawButtons(); showMessage('loading');
    try {
        const nextSchema = validateSchema(await apiGetJson('sett_menu.json'));
        const ids = new Set(nextSchema.menu[0].val.map(menuEntry).map(entry => entry.section).filter(Boolean));
        schema = nextSchema;
        sections = [...ids].map(id => ({id, meta:schema.meta[id], fields:schema[id], variants:new Map()}));
        settingsReady = true;
        drawSettings(); startPolling();
        settingNotice('');
        showMessage('connected');
    } catch (error) {
        settingNotice(lang('settings_load_failed')); showFailure(error);
        return false;
    } finally { setBusy(false); }
}
async function reset() {
    if (settingsBusy || !settingsReady || !confirm(lang('reset_confirm'))) return;
    setBusy(true);
    try { await apiCommand(schema.commands.reset); settingNotice(lang('reset_requested')); }
    catch (_) { settingNotice(lang('reset_unknown')); }
    finally { setBusy(false); }
}
