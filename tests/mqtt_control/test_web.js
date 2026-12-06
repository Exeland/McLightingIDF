const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');

const source = fs.readFileSync('web_interface/js/settings.js', 'utf8');
const read = path => JSON.parse(fs.readFileSync(path, 'utf8').replace(/^\uFEFF/, ''));
const fixture = read('tests/mqtt_control/settings_fixture.json');
const production = read('web_interface/sett_menu.json');

function harness(locale, responses) {
    const dict = read('web_interface/lang/' + locale + '.lang');
    function element(tag, textContent) {
        return {tag, textContent, dataset:{}, children:[], events:{}, hidden:false,
            get firstChild() {return this.children[0];},
            append(...items) {this.children.push(...items);},
            appendChild(item) {this.append(item);}, replaceChildren() {this.children = [];},
            setAttribute(key,value) {this[key] = value;},
            addEventListener(key,action) {this.events[key] = action;}};
    }
    const elements = Object.fromEntries(['settingsList','sett_btns','settings_notice','status'].map(id => [id,element('div')]));
    const gets = [], posts = [], commands = [], notices = [];
    let exported, poll, rejectPost = false;
    const context = vm.createContext({URLSearchParams, element, _: id => elements[id], lang: key => dict[key] || key,
        bytes: value => Buffer.byteLength(value), document:{querySelectorAll:() => [],hidden:false},
        commandUrl(command) {if (Buffer.byteLength(command) > 95) throw Error('command too long');},
        apiGetJson: async url => {
            gets.push(url); assert.ok(url in responses,url);
            const response = await responses[url];
            if (response instanceof Error) throw response;
            return structuredClone(response);
        },
        apiRequest: async (url, opts) => {if (rejectPost) throw Error('HTTP 503'); posts.push([url,new URLSearchParams(opts.body)]); return 'OK';},
        apiCommand: async command => {commands.push(command);},
        showMessage: (...args) => notices.push(args), confirm: () => true,
        setTimeout: fn => {poll = fn;}, clearTimeout() {},
        download_file: (_, data) => {exported = JSON.parse(JSON.stringify(data));}});
    const run = script => vm.runInContext(script,context);
    run(source);
    function control(key) {return run(`rows.get(${JSON.stringify(key)})`).controls[0];}
    function edit(key, props) {
        const input = control(key); Object.assign(input,props); input.events.input();
    }
    return {run,edit,control,elements,gets,posts,commands,notices,exported:() => exported,
        poll:() => poll(), failPost: () => {rejectPost = true;}};
}

async function unknownSection() {
    const responses = {'sett_menu.json':structuredClone(fixture),
        'sett_fixture.json':{tag:'test',level:2,gate:false,style:'a',details:'',version:'1.0'}};
    const h = harness('en',responses);
    await h.run('load()');
    assert.equal(h.elements.settingsList.firstChild.dataset.group,'test_device');
    assert.equal(h.control('test_device.tag').value,'test');
    assert.equal(h.run('rows.get("test_device.version").output.textContent'),'1.0');
    assert.equal(h.run('rows.get("test_device.details").row.hidden'),true);
    h.edit('test_device.gate',{checked:true});
    assert.equal(h.run('rows.get("test_device.details").row.hidden'),false);
    assert.equal(h.control('test_device.details').disabled,true);
    h.edit('test_device.style',{value:'b'});
    assert.equal(h.control('test_device.details').disabled,false);
    h.edit('test_device.level',{valueAsNumber:3});
    await h.run('save()'); assert.equal(h.posts.length,0);
    h.edit('test_device.level',{valueAsNumber:4});
    h.edit('test_device.tag',{value:'\u044f\u044f\u044f'});
    await h.run('save()'); assert.equal(h.posts.length,0);
    h.edit('test_device.tag',{value:'new'});
    await h.run('save()'); assert.equal(h.posts[0][1].get('level'),'4');
    await h.run('save()'); assert.equal(h.posts.length,1);
    h.run('importSettings({test_device:[{id:"tag",val:"abc"}]}); exportSettings()');
    assert.equal(h.exported().test_device.find(field => field.id === 'tag').val,'abc');
    responses['sett_menu.json'].test_device.reverse();
    responses['sett_menu.json'].test_device.find(field => field.id === 'style').opt.push('c');
    await h.run('load()');
    assert.equal(h.run('[...rows.keys()][0]'),'test_device.version');
    assert.equal(h.control('test_device.style').children.at(-1).value,'c');
    responses['sett_menu.json'].test_device.push(responses['sett_menu.json'].test_device[0]);
    assert.equal(await h.run('load()'),false);
}

async function device(locale) {
    const mqtt = {profile:'custom',enabled:true,host:'broker',port:1883,base_topic:'base',
        username:'test',client_id:'',password_set:true,device_id:'device',status:'ERROR',error:'refused'};
    const responses = {'sett_menu.json':production,'sett_mqtt.json':mqtt,
        'sett_mqtt.json?profile=rocket':{...mqtt,host:'',base_topic:'',username:'rocket'}};
    for (const id of ['auth','ap','nw','sys']) responses['sett_' + id + '.json'] = read('web_interface/sett_' + id + '.json');
    const h = harness(locale,responses);
    await h.run('load()');
    assert.deepEqual(h.elements.settingsList.children.map(el => el.dataset.group),['auth','ap','nw','mqtt','sys']);
    assert.equal(h.control('mqtt.password').value,'');
    assert.equal(h.run('rows.get("mqtt.password").clear'),undefined);
    assert.equal(h.run('rows.has("mqtt.status")'),false);
    assert.equal(production.meta.mqtt.poll,undefined);
    h.edit('mqtt.password',{value:'new-secret'});
    h.edit('mqtt.host',{value:'other-broker'});
    h.edit('mqtt.profile',{value:'rocket'});
    assert.equal(h.control('mqtt.username').value,'rocket');
    assert.equal(h.run('rows.get("mqtt.host").row.hidden'),true);
    h.edit('mqtt.enabled',{checked:false});
    h.edit('mqtt.client_id',{value:'kitchen-1'});
    await h.run('save()');
    assert.equal(h.posts[0][0],'sett_mqtt.json');
    assert.equal(h.posts[0][1].has('password'),false);
    assert.equal(h.posts[0][1].get('client_id'),'kitchen-1');
    assert.equal(h.posts[0][1].has('host'),false);
    h.edit('mqtt.profile',{value:'custom'});
    assert.equal(h.control('mqtt.host').value,'other-broker');
    assert.equal(h.control('mqtt.password').value,'new-secret');
    h.run('exportSettings()');
    assert.equal(JSON.stringify(h.exported()).includes('secret'),false);
    assert.equal(h.exported().auth.length,0);
    assert.equal(h.exported().mqtt.some(field => field.id === 'status'),false);
    h.run('importSettings({sys:[{id:"led_cnt",val:12}]})');
    await h.run('save()');
    assert.equal(h.posts[1][1].get('password'),'new-secret');
    assert.deepEqual(h.commands,['set sys.led_cnt 12','save settings']);
    h.edit('mqtt.host',{value:'third-broker'});
    await h.run('save()');
    assert.equal(h.posts[2][1].has('password'),false);
    h.edit('ap.ssid',{value:'changed'});
    h.edit('mqtt.host',{value:'try-again'});
    h.failPost();
    await h.run('save()');
    assert.equal(h.control('mqtt.host').value,'try-again');
    assert.ok(h.elements.settings_notice.textContent.includes('1/2'));
}

(async () => {
    await unknownSection();
    await device('ru');
    await device('en');
    console.log('PASS unknown schema and MQTT settings RU/EN');
})().catch(err => {console.error(err); process.exitCode = 1;});
