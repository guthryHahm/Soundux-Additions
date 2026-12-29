// Run with node --test tests/outputs.test.js. No desktop or audio server required.
const test = require('node:test');
const assert = require('node:assert/strict');

const discord = { application: 'Discord', name: 'WebRTC capture' };
const other = { application: 'Other', name: 'WebRTC capture' };
const state = { outputs: [], settings: { outputs: ['Discord'] } };
const store = {
    state,
    _actions: {},
    _mutations: { setOutputs: [items => { state.outputs = items; }] },
    commit(key, items) { this._mutations[key][0](items); }
};

global.window = {};
require('../src/ui/impl/webview/outputs.js');
window.getStore = () => store;

test('automatic refresh keeps unavailable preferences and restores by application ID', async () => {
    window.getOutputs = async () => [other];
    await window.sounduxRefreshOutputs();
    assert.deepEqual(state.settings.outputs, ['Discord']);
    assert.equal(state.selectedOutputs[0].application, 'Discord (unavailable)');
    assert.equal(state.selectedOutputs[0].disabled, true);
    window.getOutputs = async () => [other, discord];
    await window.sounduxRefreshOutputs();
    assert.deepEqual(state.selectedOutputs, [discord]);
    assert.deepEqual(state.outputs, [other, discord]);
});

test('manual refresh preserves multiple preferences and explicit clearing', async () => {
    store.commit('setSelectedOutputs', [other, discord]);
    window.getOutputs = async () => [discord];
    await store._actions.getOutputs[0]();
    assert.deepEqual(state.settings.outputs, ['Other', 'Discord']);
    assert.equal(state.selectedOutputs[0].disabled, true);
    assert.equal(state.selectedOutputs[1], discord);
    store.commit('setSelectedOutputs', []);
    assert.deepEqual(state.outputs, [discord]);
    await store._actions.getOutputs[0]();
    assert.deepEqual(state.selectedOutputs, []);
    assert.deepEqual(state.settings.outputs, []);
});

test('late replies cannot revert a selection or a newer list', async () => {
    let resolve;
    window.getOutputs = () => new Promise(done => { resolve = done; });
    const pending = window.sounduxRefreshOutputs();
    store.commit('setSelectedOutputs', [other]);
    window.getOutputs = async () => [other];
    await window.sounduxRefreshOutputs();
    resolve([discord]);
    await pending;
    assert.deepEqual(state.selectedOutputs, [other]);
    assert.deepEqual(state.outputs, [other]);
    assert.deepEqual(state.settings.outputs, ['Other']);
});
