// Only the selected index changes on a tab click. Replacing the entire Vuex
// settings object also invalidates every mounted sound list, theme and locale.
function installTabNavigation(store) {
    deferSoundRows(store);
    installTabAvailability(store);
    store._actions.setActiveTabIndex = [async index => {
        if (!Number.isInteger(index) || index < 0 || index >= store.state.tabs.length ||
            index === store.state.settings.selectedTab) return;
        store.commit('setActiveTabIndex', index);
        await window.sounduxSelectTab(index);
    }];

    const style = document.createElement('style');
    style.textContent = `
        .v-tabs-items .v-window__container,
        .v-tabs-items .v-window-item { transition: none !important; }
        .v-tabs-items .v-window-item:not(.v-window-item--active) { display: none !important; }
    `;
    document.head.appendChild(style);
}

// Show availability without editing the saved tab names. The compiled UI
// copies only sounds from refresh/sort results, so also transfer the flag.
function installTabAvailability(store) {
    if (!store.watch) return;
    const style = document.createElement('style');
    document.head.appendChild(style);
    store.watch(state => (state.tabs || []).map(tab => tab.unavailable ? '1' : '0').join(''),
        flags => {
            style.textContent = Array.from(flags, (flag, index) => flag === '1' ?
                `.v-tabs-bar .v-slide-group__wrapper > .v-tab:nth-child(${index + 1})::after {
                    content: " (unavailable)"; color: #e89346; margin-left: 4px;
                }` : '').join('\n');
        }, { immediate: true });

    for (const name of ['refreshTab', 'setSortMode']) {
        const original = window[name];
        if (typeof original !== 'function') continue;
        window[name] = async (...args) => {
            const result = await original.apply(window, args);
            const tab = store.state.tabs[args[0]];
            if (result && tab && tab.path === result.path)
                tab.unavailable = !!result.unavailable;
            return result;
        };
    }
}

// A sound row mounts two tooltips, a menu and several Vuetify controls.
// Keep the original row and its search target, but defer mounting controls
// below the viewport until the user scrolls near them.
function deferSoundRows(store) {
    const Vue = store._vm?.$options?._base;
    if (!Vue || !window.IntersectionObserver) return;

    const pending = new WeakMap();
    const observer = new IntersectionObserver(entries => {
        for (const entry of entries) {
            if (!entry.isIntersecting) continue;
            const row = pending.get(entry.target);
            if (row) row.ready = true;
            observer.unobserve(entry.target);
            pending.delete(entry.target);
        }
    }, { rootMargin: '240px', scrollMargin: '240px' });

    const DeferredRow = Vue.extend({
        props: ['soundId'],
        data: () => ({ ready: false }),
        mounted() {
            pending.set(this.$el, this);
            observer.observe(this.$el);
        },
        beforeDestroy() {
            observer.unobserve(this.$el);
            pending.delete(this.$el);
        },
        render(h) {
            if (this.ready) return this.$slots.default[0];
            return h('div', { attrs: { id: 'sound-' + this.soundId }, style: { height: '48px' } });
        }
    });

    Vue.mixin({
        beforeCreate() {
            if (this.$options.name !== 'ListView') return;
            const render = this.$options.render;
            this.$options.render = function(h) {
                const list = render.call(this, h);
                // The pinned ListView renders v-list > v-list-item-group > div[key=sound.id].
                const group = list.componentOptions?.children?.[0]?.componentOptions;
                if (!group?.children || group.children.length < 40) return list;
                const eager = Math.ceil(window.innerHeight / 48) + 2;
                group.children = group.children.map((row, index) => {
                    if (index < eager || row.key == null) return row;
                    return h(DeferredRow, { key: row.key, props: { soundId: row.key } }, [row]);
                });
                return list;
            };
        }
    });
}
