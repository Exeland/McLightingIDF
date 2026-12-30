// Headless DOM smoke test of the actual compressed resources. No controller required.
const fs = require('node:fs');
const path = require('node:path');
const {pathToFileURL} = require('node:url');
const {gunzipSync} = require('node:zlib');
const {spawnSync} = require('node:child_process');
const assert = require('node:assert/strict');

const chrome = process.env.CHROME || (process.platform === 'win32'
    ? 'C:/Program Files/Google/Chrome/Application/chrome.exe' : 'chromium');
const header = fs.readFileSync('user_components/http_app/web_assets.h','utf8');
const bin = fs.readFileSync('user_components/http_app/web_assets.bin');
function asset(name) {
    const number = key => Number(header.match(new RegExp('WEB_'+key+'_'+name+' (\\d+)'))[1]);
    const start = number('OFFSET');
    return gunzipSync(bin.subarray(start,start+number('LENGTH'))).toString();
}

// Executed after site.js and settings.js, before body.onload.
function probe(locale,dict,schemaData) {
    const log=[], posts=[];
    let fail=true;
    const mock = {
        'lang/default.lang':dict,'sett_menu.json':schemaData,
        'sett_sys.json':{lang:locale,led_cnt:22,led_order:'RGB',direct_filtered:false,direct_enabled:false,direct_ip:''},
        'sett_mqtt.json':{enabled:true,profile:'custom',host:'broker',port:1883,base_topic:'base',
            client_id:'client',username:'before',password_set:true},
        'sett_mqtt.json?profile=rocket':{host:'',port:1883,base_topic:''}
    };
    const pause = () => new Promise(resolve=>setTimeout(resolve,35));
    const check = (v,msg) => {if (!v) throw Error(msg);};
    apiRequest = async (url,options={}) => {
        if (options.method==='POST') {posts.push([url,options.body]);return 'OK';}
        log.push(url);
        if (url==='sett_mqtt.json' && fail) throw Error('HTTP 503');
        if (url==='sett_sys.json') await pause();
        if (!mock[url]) throw Error('Unexpected request');
        return JSON.stringify(mock[url]);
    };
    addEventListener('load',async () => {
        const group = id => document.querySelector('[data-group="'+id+'"]');
        const toggle = id => group(id).querySelector('summary').click();
        const edit = (id,val) => {
            const input=document.getElementById(id);
            input.value=val;
            input.dispatchEvent(new Event('input',{bubbles:true}));
        };
        try {
            await pause();
            check(log.join(',')==='lang/default.lang,sett_menu.json','initial GET');
            check(document.querySelectorAll('details').length===7 && !document.querySelector('details[open]'),'groups');
            check(group('leds').firstChild.textContent===dict.map_leds && dict.lang===locale,'translation');
            toggle('mqtt'); await pause();
            check(group('mqtt').querySelector('button').textContent===dict.settings_retry,'retry');
            check(group('map_editor').href.endsWith('/ledmap.html') && group('map_editor').offsetWidth,'map');
            toggle('leds');toggle('sys');toggle('direct_udp');
            await pause();await pause();await pause();
            check(_('sys_led_cnt').value==='22','hydrate');
            edit('sys_led_cnt','23');
            toggle('leds');await pause();toggle('leds');await pause();
            check(_('sys_led_cnt').value==='23' && log.filter(url=>url==='sett_sys.json').length===1,'cache');
            check(_('sys_direct_ip').closest('.setting-row').hidden,'hidden');
            _('sys_direct_filtered').click();
            check(!_('sys_direct_ip').closest('.setting-row').hidden,'visible');
            edit('sys_direct_ip','192.168.1.1');_('save_settings').click();await pause();
            check(posts.length===1 && posts[0][0]==='sett_sys.json' && posts[0][1].includes('led_cnt=23'),'save');
            fail=false;group('mqtt').querySelector('button').click();await pause();
            edit('mqtt_username','edited');edit('mqtt_host','local');edit('mqtt_profile','rocket');
            check(_('mqtt_username').value==='edited' && _('mqtt_host').closest('.setting-row').hidden,'rocket');
            edit('mqtt_profile','custom');
            check(_('mqtt_host').value==='local' && _('mqtt_username').value==='edited','custom');
            check(document.documentElement.scrollWidth<=innerWidth,'overflow');
            check(log.length===6,'extra requests');
            document.body.dataset.result='PASS';
        } catch(e) { document.body.dataset.result=e.message; }
    });
}
fs.mkdirSync('.scratch',{recursive:true});
const dir=fs.mkdtempSync(path.resolve('.scratch/settings-dom-'));
fs.mkdirSync(path.join(dir,'js'));
for (const [file,key] of Object.entries({'js/site.js':'sitejs','js/settings.js':'settingsjs','style.css':'stylecss'}))
    fs.writeFileSync(path.join(dir,file),asset(key));
for (const locale of ['ru','en']) {
    const script='('+probe.toString()+')("'+locale+'",'+asset(locale+'lang')+','+asset('sett_menujson')+');';
    const html=asset('settingshtml').replace('</head>',()=>'<script>'+script+'</script></head>');
    const file=path.join(dir,locale+'.html');
    fs.writeFileSync(file,html);
    const result=spawnSync(chrome,['--headless','--disable-gpu','--no-first-run','--disable-background-networking',
        '--user-data-dir='+path.join(dir,'profile-'+locale),'--window-size=390,850','--virtual-time-budget=3000',
        '--dump-dom',pathToFileURL(file).href],{encoding:'utf8',timeout:30000,windowsHide:true});
    if (result.error) throw result.error;
    assert.equal(result.status,0,result.stderr.slice(-500));
    assert.equal(result.stdout.match(/<body[^>]*data-result="([^"]+)"/)?.[1],'PASS',locale);
    console.log('PASS Chrome DOM '+locale+' lazy groups, failure/retry, map, sys save, MQTT switching');
}
