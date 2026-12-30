const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const {gunzipSync} = require('node:zlib');

const source = fs.readFileSync('web_interface/js/settings.js', 'utf8');
const read = path => JSON.parse(fs.readFileSync(path, 'utf8').replace(/^\uFEFF/, ''));
const fixture = read('tests/mqtt_control/settings_fixture.json');
const index = fs.readFileSync('user_components/http_app/web_assets.h', 'utf8');
const offset = Number(index.match(/WEB_OFFSET_sett_menujson (\d+)/)[1]);
const length = Number(index.match(/WEB_LENGTH_sett_menujson (\d+)/)[1]);
const bundle = fs.readFileSync('user_components/http_app/web_assets.bin');
const production = JSON.parse(gunzipSync(bundle.subarray(offset, offset + length)));
assert.equal(production.sys.find(field => field.id === 'led_cnt').max, 128);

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
        apiRequest: async (url, opts) => {if (rejectPost && url === 'sett_mqtt.json') throw Error('HTTP 503'); posts.push([url,new URLSearchParams(opts.body)]); return 'OK';},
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
    const group = id => elements.settingsList.children.find(item => item.dataset.group===id);
    function toggle(id,open=true) {
        const node=group(id);
        node.open=open;
        node.events.toggle();
    }
    const settle = () => Promise.allSettled(run('sections.map(s=>s.pending)'));
    return {run,edit,control,group,toggle,settle,elements,gets,posts,commands,notices,exported:() => exported,
        poll:() => poll(), failPost: () => {rejectPost = true;}};
}

async function unknownSection() {
    const responses = {'sett_menu.json':structuredClone(fixture),
        'sett_fixture.json':{tag:'test',level:2,gate:false,style:'a',details:'',version:'1.0'}};
    const h = harness('en',responses);
    await h.run('load()'); await h.settle();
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
    await h.run('importSettings({test_device:[{id:"tag",val:"abc"}]})');
    await h.run('exportSettings()');
    assert.equal(h.exported().test_device.find(field => field.id === 'tag').val,'abc');
    responses['sett_menu.json'].test_device.reverse();
    responses['sett_menu.json'].test_device.find(field => field.id === 'style').opt.push('c');
    await h.run('load()'); await h.settle();
    assert.equal(h.run('[...rows.keys()][0]'),'test_device.version');
    assert.equal(h.control('test_device.style').children.at(-1).value,'c');
    responses['sett_menu.json'].test_device.push(responses['sett_menu.json'].test_device[0]);
    assert.equal(await h.run('load()'),false);
}

function deviceResponses(profile='custom') {
    const mqtt = {profile,enabled:true,host:'broker',port:1883,base_topic:'base',
        username:'test',client_id:'',password_set:true,device_id:'device',status:'ERROR',error:'refused'};
    const rocket = {...mqtt,host:'',base_topic:''};
    return {'sett_menu.json':production,
        'sett_mqtt.json':profile==='custom'?mqtt:rocket,
        ['sett_mqtt.json?profile='+(profile==='custom'?'rocket':'custom')]:profile==='custom'?rocket:mqtt,
        'sett_sys.json':{lang:'en',led_cnt:17,led_order:'GRB',direct_enabled:false,direct_filtered:false,direct_ip:''},
        'sett_auth.json':{pswd:'auth-secret'}, 'sett_ap.json':{ssid:'test',pswd:'ap-secret'},
        'sett_nw.json':{enbl:false,ssid:'',pswd:''}};
}

async function device(locale) {
    const responses = deviceResponses();
    const h = harness(locale,responses);
    await h.run('load()'); await h.settle();
    assert.deepEqual(h.elements.settingsList.children.map(el => el.dataset.group),
        ['auth','ap','nw','mqtt','leds','map_editor','direct_udp','sys']);
    assert.equal(h.group('map_editor').href,'ledmap.html');
    assert.deepEqual(h.gets,['sett_menu.json']);
    assert.equal(h.run('rows.size'),0);
    await h.run('save()');
    assert.equal(h.posts.length,0);
    h.toggle('mqtt');
    await h.settle();
    assert.deepEqual(h.gets,['sett_menu.json','sett_mqtt.json','sett_mqtt.json?profile=rocket']);
    assert.equal(h.control('mqtt.password').value,'');
    assert.equal(h.run('rows.get("mqtt.password").clear'),undefined);
    assert.equal(h.run('rows.has("mqtt.status")'),false);
    assert.equal(production.meta.mqtt.poll,undefined);
    h.edit('mqtt.password',{value:'new-secret'});
    h.edit('mqtt.username',{value:'after'});
    h.edit('mqtt.host',{value:'other-broker'});
    h.edit('mqtt.port',{valueAsNumber:1884});
    h.edit('mqtt.profile',{value:'rocket'});
    assert.equal(h.control('mqtt.username').value,'after');
    assert.equal(h.control('mqtt.password').value,'new-secret');
    assert.equal(h.run('rows.get("mqtt.host").row.hidden'),true);
    h.edit('mqtt.enabled',{checked:false});
    h.edit('mqtt.client_id',{value:'kitchen-1'});
    await h.run('save()');
    assert.equal(h.posts[0][0],'sett_mqtt.json');
    assert.deepEqual(Object.fromEntries(h.posts[0][1]),{enabled:'false',profile:'rocket',
        client_id:'kitchen-1',username:'after',password:'new-secret'});
    assert.equal(h.run('pendingOtherProfiles()'),true);
    assert.equal(h.gets.length,3);
    await h.run('exportSettings()');
    assert.equal(h.gets.length,7);
    assert.equal(JSON.stringify(h.exported()).includes('secret'),false);
    assert.equal(h.exported().auth.length,0);
    assert.equal(h.exported().mqtt.some(field => field.id === 'status'),false);
    assert.ok(!('leds' in h.exported()) && !('map_editor' in h.exported()));
    assert.deepEqual(h.exported()._variants.mqtt.custom.map(f=>f.id),['host','port','base_topic']);
    h.edit('mqtt.profile',{value:'custom'});
    assert.equal(h.control('mqtt.host').value,'other-broker');
    assert.equal(h.control('mqtt.port').value,1884);
    assert.equal(h.control('mqtt.password').value,'');
    assert.ok(h.control('mqtt.password').placeholder);
    assert.equal(h.control('mqtt.username').value,'after');
    for (const count of [127,128])
        await h.run('importSettings({sys:[{id:"led_cnt",val:'+count+'}]})');
    for (const count of [129,384])
        await assert.rejects(h.run('importSettings({sys:[{id:"led_cnt",val:'+count+'}]})'));
    await h.run('importSettings({sys:[{id:"led_cnt",val:12}]})');
    await h.run('save()');
    assert.equal(h.posts[1][1].has('password'),false);
    assert.equal(h.posts[1][1].get('host'),'other-broker');
    assert.equal(h.posts[2][0],'sett_sys.json');
    assert.equal(h.posts[2][1].get('led_cnt'),'12');
    assert.deepEqual(h.commands,[]);
    h.edit('mqtt.host',{value:'third-broker'});
    await h.run('save()');
    assert.equal(h.posts[3][1].has('password'),false);
    h.edit('ap.ssid',{value:'changed'});
    h.edit('mqtt.host',{value:'try-again'});
    h.failPost();
    await h.run('save()');
    assert.equal(h.control('mqtt.host').value,'try-again');
    assert.ok(h.elements.settings_notice.textContent.includes('1/2'));
    assert.equal(h.run('changesFor(sections.find(s=>s.id==="ap")).length'),0);
}

async function lazy() {
    const r=deviceResponses(), h=harness('en',r);
    const sys=r['sett_sys.json'];
    let resolve;
    r['sett_sys.json']=new Promise(done=>{resolve=done;});
    r['sett_mqtt.json']=Error('HTTP 503');
    await h.run('load()');
    h.toggle('leds'); h.toggle('leds',false); h.toggle('direct_udp'); h.toggle('sys');
    assert.equal(h.run('rows.size'),0);
    assert.deepEqual(h.gets,['sett_menu.json','sett_sys.json']);
    resolve(sys); await h.settle();
    assert.equal(h.control('sys.led_cnt').value,17);
    assert.equal(h.control('sys.direct_enabled').checked,false);
    assert.equal(h.control('sys.direct_ip').value,'');
    assert.equal(h.run('rows.get("sys.direct_ip").row.hidden'),true);
    h.edit('sys.direct_filtered',{checked:true});
    assert.equal(h.run('rows.get("sys.direct_ip").row.hidden'),false);
    await h.run('save()'); assert.equal(h.posts.length,0);
    h.edit('sys.direct_ip',{value:'192.168.1.1'});
    h.toggle('leds'); h.edit('sys.led_cnt',{valueAsNumber:22});
    h.toggle('leds',false); h.toggle('leds');
    assert.equal(h.gets.length,2);
    await h.run('save()'); await h.run('save()');
    assert.equal(h.posts.length,1);
    assert.deepEqual(Object.fromEntries(h.posts[0][1]),{led_cnt:'22',direct_filtered:'true',direct_ip:'192.168.1.1'});
    assert.equal(h.gets.length,2);
    h.edit('sys.led_cnt',{valueAsNumber:23});
    h.toggle('mqtt'); await h.settle();
    assert.equal(h.group('map_editor').href,'ledmap.html');
    assert.equal(h.run('rows.has("mqtt.username")'),false);
    await h.run('exportSettings()');
    assert.equal(h.exported(),undefined);
    assert.equal(h.control('sys.led_cnt').valueAsNumber,23);
    await assert.rejects(h.run('importSettings({sys:[{id:"led_cnt",val:5}],mqtt:[{id:"enabled",val:true}]})'));
    assert.equal(h.run('sectionValues(sections.find(s=>s.id==="sys")).led_cnt'),23);
    r['sett_mqtt.json']=deviceResponses()['sett_mqtt.json'];
    h.group('mqtt').children.at(-1).events.click(); await h.settle();
    assert.equal(h.control('mqtt.username').value,'test');
    for (const led_cnt of [undefined,0,'12',null]) {
        r['sett_sys.json']={...sys,led_cnt};
        if(led_cnt===undefined) delete r['sett_sys.json'].led_cnt;
        await h.run('load()'); await h.settle();
        assert.equal(h.run('rows.has("sys.led_cnt")'),false);
    }
    r['sett_sys.json']=new Promise(done=>{resolve=done;});
    await h.run('load()');
    const old=h.settle();
    r['sett_sys.json']={...sys,led_cnt:41};
    await h.run('load()'); await h.settle();
    resolve(sys); await old;
    assert.equal(h.control('sys.led_cnt').value,41);
}

async function legacy() {
    const r=deviceResponses('rocket'),h=harness('ru',r);
    await h.run('load()');
    await h.run('importSettings({mqtt:[{id:"username",val:"user"}],_variants:{mqtt:{custom:[{id:"username",val:"user"},{id:"host",val:"custom-host"}]}}});').then(()=>h.run('drawSettings()'));
    assert.deepEqual(h.gets,['sett_menu.json','sett_mqtt.json','sett_mqtt.json?profile=custom']);
    assert.equal(h.control('mqtt.username').value,'user');
    h.edit('mqtt.profile',{value:'custom'});
    assert.equal(h.control('mqtt.host').value,'custom-host');
    h.edit('mqtt.profile',{value:'rocket'});
    const file=h.elements.sett_btns.firstChild;
    file.files=[{size:123,text:async()=>JSON.stringify({mqtt:[{id:'username',val:'one'}],
        _variants:{mqtt:{custom:[{id:'username',val:'two'}]}}})}];
    await file.events.change();
    assert.equal(h.elements.settings_notice.textContent,read('web_interface/lang/ru.lang').settings_conflict);
    assert.equal(h.run('sections.find(s=>s.id==="mqtt").draft.username'),'user');
    assert.equal(h.posts.length,0);
}

async function viewVariants() {
    const config = structuredClone(fixture);
    const responses = {'sett_menu.json':config,
        'sett_fixture.json':{tag:'test',level:2,gate:false,style:'a',details:'',version:'1.0'},
        'sett_sample.json':{foo:0}};
    const h = harness('en',responses);
    h.run('settingsViews.set("sample", "sample.html");');
    // No meta or default value for a new section.
    config.sample = [{id:'foo',html:'inpt',type:'num',label:'Foo',min:0,max:10,step:1}];
    config.menu[0].val = [{id:'go',view:'sample',label:'Original'},'sample','test_device',
        {id:'other',view:'sample',label:'Other link'}];
    await h.run('load()'); await h.settle();
    assert.deepEqual(h.elements.settingsList.children.map(el => el.dataset.group),['go','sample','test_device','other']);
    assert.equal(h.elements.settingsList.children[0].href,'sample.html');
    assert.equal(h.elements.settingsList.children[3].href,'sample.html');
    config.menu[0].val = ['test_device',{id:'go',view:'sample',label:'Renamed'},'sample'];
    await h.run('load()'); await h.settle();
    assert.deepEqual(h.elements.settingsList.children.map(el => el.dataset.group),['test_device','go','sample']);
    assert.equal(h.elements.settingsList.children[1].firstChild.textContent,'Renamed');
    assert.equal(h.control('sample.foo').value,0);
    h.edit('sample.foo',{valueAsNumber:3});
    await h.run('save()');
    assert.equal(h.posts[0][0],'sett_sample.json');
    assert.equal(h.posts[0][1].get('foo'),'3');
    config.meta.sample={load:{url:'../bad.json'}};
    assert.equal(await h.run('load()'),false);
}

module.exports = (async () => {
    assert.deepEqual(Object.keys(production.meta),['mqtt']);
    for (const id of ['sys','mqtt','auth','ap','nw'])
        for (const field of production[id]) assert.ok(!('val' in field));
    await lazy();
    await legacy();
    await unknownSection();
    await viewVariants();
    await device('ru');
    await device('en');
    console.log('PASS unknown schema and MQTT settings RU/EN');
})();
