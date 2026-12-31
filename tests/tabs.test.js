// Exercise the Linux scripts in the same order as the WebKit injection.
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const path = require('node:path');

test('tab navigation only changes the selected index and ignores invalid or repeat clicks', async () => {
    const selected = [];
    const store = {
        state: { tabs: [{}, {}], settings: { selectedTab: 1, outputs: ['Discord'] } },
        _actions: {}, _mutations: {},
        commit(name, index) {
            assert.equal(name, 'setActiveTabIndex');
            this.state.settings.selectedTab = index;
        }
    };
    const context = vm.createContext({
        window: { sounduxSelectTab: index => selected.push(index) },
        document: { createElement: () => ({}), head: { appendChild() {} } }
    });
    for (const script of ['tabs.js', 'outputs.js']) {
        vm.runInContext(fs.readFileSync(path.join(__dirname, '../src/ui/impl/webview', script), 'utf8'), context);
    }
    context.window.getStore = () => store;
    for (const index of [undefined, null, -1, 2, 1, 0, 0, 1, 0]) {
        await store._actions.setActiveTabIndex[0](index);
    }
    assert.deepEqual(selected, [0, 1, 0]);
    assert.deepEqual(store.state.settings, { selectedTab: 0, outputs: ['Discord'] });
});

test('unavailable labels clear on refresh without changing folder names', async () => {
    const tab = { name: 'Sounds', path: '/mnt/test', unavailable: true };
    const style = {};
    const store = { state: { tabs: [tab] }, watch(get, callback) {
        this.render = () => callback(get(this.state));
        this.render();
    }};
    const context = vm.createContext({
        window: { refreshTab: async () => ({ path: tab.path, unavailable: false }) },
        document: { createElement: () => style, head: { appendChild() {} } }
    });
    vm.runInContext(fs.readFileSync(path.join(__dirname, '../src/ui/impl/webview/tabs.js'), 'utf8'), context);
    context.installTabAvailability(store);
    assert.match(style.textContent, /unavailable/);
    await context.window.refreshTab(0);
    store.render();
    assert.equal(style.textContent, '');
    assert.equal(tab.name, 'Sounds');
});
