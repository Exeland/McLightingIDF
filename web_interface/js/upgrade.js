'use strict';
let otaState = 'idle';
function setProgress(value) { _('progressBar').value = value; _('progress_value').value = value + '%'; }
function Mess(text) { _('sate_load').textContent = text; }
function setOtaState(state) {
    otaState = state;
    const locked = !['idle','failed'].includes(state);
    _('newfile').disabled = locked;
    _('btn_upld').disabled = locked || !validFile(_('newfile').files[0]);
    _('overlay').style.display = state === 'sending' || state === 'validating' ? 'block' : 'none';
}
function validFile(file) { return !!file && file.size > 0 && /\.bin$/i.test(file.name); }
function file_change() {
    if (!['idle','failed'].includes(otaState)) return;
    const file = _('newfile').files[0];
    _('sel_file').textContent = file ? file.name : lang('sel_file');
    setProgress(0); _('loaded_n_total').textContent = '';
    Mess(file && !validFile(file) ? lang('invalid_firmware') : ''); setOtaState('idle');
}
async function waitForDevice() {
    // A public language response confirms only HTTP availability, not image identity.
    for (let attempt = 0; attempt < 20; attempt++) {
        await new Promise(resolve => setTimeout(resolve, attempt === 0 ? 6000 : 3000));
        try {
            const data = await apiGetJson('lang/default.lang');
            if (!data || !['ru','en'].includes(data.lang)) continue;
            Mess(lang('device_available')); showMessage('connected');
            const link = _('ota_login'); link.hidden = false; return;
        } catch (_) { /* bounded polling, no firmware retry */ }
    }
    Mess(lang('reconnect_failed')); _('ota_login').hidden = false;
}
function upload() {
    if (!['idle','failed'].includes(otaState)) return;
    const file = _('newfile').files[0];
    if (!validFile(file)) { Mess(lang('invalid_firmware')); return; }
    if (!confirm(lang('ota_confirm'))) return;
    setOtaState('sending'); _('ota_login').hidden = true; setProgress(0);
    Mess(lang('uploading'));
    const xhr = new XMLHttpRequest();
    xhr.open('POST', commandUrl('ota'), true); xhr.timeout = 240000;
    xhr.upload.onprogress = event => {
        if (event.lengthComputable && event.total > 0) {
            setProgress(Math.min(100, Math.round(100 * event.loaded / event.total)));
            _('loaded_n_total').textContent = event.loaded + ' / ' + event.total + ' B';
        }
    };
    xhr.upload.onload = () => { if (otaState === 'sending') { setProgress(100); setOtaState('validating'); Mess(lang('ota_validating')); } };
    xhr.onload = () => {
        const response = xhr.responseText.trim();
        if (xhr.status === 200 && response === 'File uploaded successfully - reboot in 5s!') {
            reportWebStatus('OK', xhr.status);
            setOtaState('committed'); Mess(lang('ota_rebooting')); waitForDevice();
        } else if (xhr.status === 200 && response === 'File uploaded successfully - manual reboot required!') {
            reportWebStatus('OK', xhr.status);
            setOtaState('committed'); Mess(lang('ota_manual_reboot')); _('ota_login').hidden = false;
        } else {
            reportWebStatus(xhr.status >= 500 ? 'DEVICE_ERROR' :
                xhr.status >= 400 ? 'HTTP_ERROR' : 'COMMAND_FAILED', xhr.status);
            // Even an HTTP error may be after a partial boot metadata update.
            setOtaState('unknown'); Mess(lang('ota_failed') + ' (HTTP ' + xhr.status + '). ' + lang('ota_check_before_retry'));
        }
    };
    xhr.onerror = xhr.ontimeout = xhr.onabort = () => {
        reportWebStatus('TRANSPORT');
        setOtaState('unknown'); Mess(lang('ota_unknown'));
    };
    try { xhr.send(file); } catch (_) { xhr.onerror(); }
}
function load() { file_change(); }
