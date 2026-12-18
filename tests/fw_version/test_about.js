const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');

const html = fs.readFileSync('web_interface/about.html', 'utf8');
const site = fs.readFileSync('web_interface/js/site.js', 'utf8');
const script = html.match(/<script>([\s\S]*?)<\/script>/)[1];
const info = {
    firmware: 'McLightingIDF',
    version: fs.readFileSync('version.txt', 'utf8').trim(),
    api_version: 1,
    git_revision: 'unknown',
    sdk_version: 'v3.4-dirty',
};

async function check(locale, status, response) {
    const dictionary = JSON.parse(fs.readFileSync(`web_interface/lang/${locale}.lang`, 'utf8'));
    const labels = Array.from(html.matchAll(/data-translate="([^"]+)"/g),
        match => ({dataset: {translate: match[1]}}));
    const fields = Array.from(html.matchAll(/data-info="([^"]+)"/g),
        match => ({dataset: {info: match[1]}, textContent: ''}));
    const elements = {
        status: {dataset: {}},
        firmwareInfo: {hidden: true, querySelectorAll: () => fields},
    };
    const requests = [];
    const document = {
        documentElement: {classList: {toggle() {}, contains() { return false; }}},
        createElement: tagName => ({tagName}),
        head: {appendChild(element) { assert.equal(element.tagName, 'link'); }},
        getElementById: id => elements[id],
        querySelectorAll: () => labels,
    };
    class XMLHttpRequest {
        open(method, path) {
            assert.equal(method, 'GET');
            this.path = path;
            requests.push(path);
        }
        send() {
            this.status = this.path === 'info.json' ? status : 200;
            this.responseText = JSON.stringify(this.path === 'info.json' ? response : dictionary);
            this.onload();
        }
    }
    const context = vm.createContext({document, XMLHttpRequest, navigator: {userAgent: ''}});
    await vm.runInContext(`${site}\n${script}\nloadLang()`, context);
    assert.deepEqual(requests, ['lang/default.lang', 'info.json']);
    assert.equal(document.documentElement.lang, locale);
    assert.ok(labels.every(label => label.textContent === dictionary[label.dataset.translate]));

    const success = status === 200 && response === info;
    assert.equal(elements.firmwareInfo.hidden, !success);
    if (success) {
        assert.deepEqual(fields.map(field => field.dataset.info), Object.keys(info));
        for (const field of fields) assert.equal(field.textContent, info[field.dataset.info]);
        assert.equal(elements.status.dataset.state, 'connected');
    } else {
        assert.ok(fields.every(field => field.textContent === ''));
        assert.equal(elements.status.dataset.state, 'disconnected');
        assert.equal(elements.status.textContent, dictionary.request_failed);
    }
}

(async () => {
    for (const locale of ['ru', 'en']) {
        await check(locale, 200, info);
        await check(locale, 503, null);
        await check(locale, 200, {...info, version: null});
    }
    console.log('About page: RU/EN rendering, HTTP 503 and invalid data PASS');
})().catch(error => { console.error(error); process.exitCode = 1; });
