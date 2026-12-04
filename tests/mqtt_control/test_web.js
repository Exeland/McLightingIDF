const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');

const source = fs.readFileSync('web_interface/js/settings.js', 'utf8');
const html = fs.readFileSync('web_interface/settings.html', 'utf8');

async function check(locale) {
    const dict = JSON.parse(fs.readFileSync(`web_interface/lang/${locale}.lang`, 'utf8'));
    const elements = Object.fromEntries([...html.matchAll(/id="(mqtt[^"]+)"/g)].map(match => [match[1], {}]));
    const posts = [];
    const values = {device_id: 'mclighting-010101010101', profile: 'custom', enabled: true,
        status: 'ERROR', error: 'refused', port: 1883, host: 'broker', base_topic: '', username: 'test', password_set: true};
    const context = vm.createContext({URLSearchParams, _: id => elements[id], lang: key => dict[key] || key,
        apiGetJson: async () => ({...values}), apiRequest: async (url, opts) => posts.push([url, opts]),
        setInterval() {}, clearInterval() {}});
    await vm.runInContext(source + '\nloadMqtt()', context);
    assert.ok(elements.mqttStatus.textContent.includes(dict.mqtt_reason_refused));
    assert.equal(elements.mqttPassword.value, '');
    await elements.mqttForm.onsubmit({preventDefault() {}});
    assert.equal(posts[0][0], 'mqtt.json');
    assert.equal(new URLSearchParams(posts[0][1].body).has('password'), false);
    elements.mqttProfile.value = 'rocket';
    await elements.mqttProfile.onchange();
    assert.equal(elements.mqttCustom.hidden, true);
    assert.equal(elements.mqttRocket.hidden, false);
    elements.mqttClear.checked = true;
    await elements.mqttForm.onsubmit({preventDefault() {}});
    const form = new URLSearchParams(posts[1][1].body);
    assert.equal(form.get('password'), '');
    assert.equal(form.has('host'), false);
}

(async () => {
    await check('ru');
    await check('en');
    console.log('PASS MQTT WEB RU/EN, broker error, profile and password handling');
})().catch(err => { console.error(err); process.exitCode = 1; });
