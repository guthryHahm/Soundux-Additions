// The pinned soundux-ui submodule ships a compiled Vuex store. Install the
// Linux actions when it publishes getStore, before its first output refresh.
(() => {
    function install(store) {
        let sequence = 0;
        async function refresh() {
            const request = ++sequence;
            const live = await window.getOutputs();
            if (request !== sequence || !Array.isArray(live)) return;

            // Read the preference after awaiting enumeration: a user may have
            // changed it while the native request was in flight.
            const settings = store.state.settings;
            const preferred = settings.useAsDefaultDevice ? [] : settings.outputs || [];
            const items = live.slice();
            const selected = preferred.map(id => {
                const match = live.find(item => item.application === id);
                if (match) return match;
                const label = id + ' (unavailable)';
                const missing = { name: label, application: label, preferredId: id, disabled: true };
                items.push(missing);
                return missing;
            });
            store.commit('setOutputs', items);
            store.commit('setSelectedOutputs', selected);
        }

        // Both startup and the manual refresh button dispatch this action.
        // The original action chooses the first live app and saves it on a miss.
        store._actions.getOutputs = [refresh];
        store._mutations.setSelectedOutputs = [items => {
            store.state.selectedOutputs = items;
            const ids = items.map(item => item.preferredId || item.application);
            store.state.settings.outputs = ids;
            // Drop a disconnected placeholder as soon as the user replaces or clears it.
            store.state.outputs = store.state.outputs.filter(item =>
                !item.preferredId || ids.includes(item.preferredId));
        }];
        window.sounduxRefreshOutputs = refresh;
    }

    Object.defineProperty(window, 'getStore', {
        configurable: true,
        set(getStore) {
            Object.defineProperty(window, 'getStore', { value: getStore, writable: true, configurable: true });
            install(getStore());
            if (window.sounduxSelectTab) installTabNavigation(getStore());
        }
    });
})();
