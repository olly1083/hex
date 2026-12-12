/* Small Tauri compatibility layer for the shared Hex Customiser frontend on Android. */
(() => {
  const handlers = new Map();
  let serial = 0;
  const mobile = window.HexMobile;
  const emit = (name, payload) => {
    for (const fn of handlers.get(name) || []) fn({ payload });
  };
  window.__hexMobileEmit = emit;
  window.__hexMobileEvent = (name, payload) => emit(name, payload);
  window.__TAURI__ = {
    core: {
      invoke(command, args = {}) {
        try {
          const raw = mobile ? mobile.invoke(command, JSON.stringify(args)) : '{}';
          const result = raw ? JSON.parse(raw) : null;
          if (command === 'link_send' && typeof result === 'string' && result.startsWith('__ERR__:')) return Promise.reject(new Error(result.slice(8)));
          return Promise.resolve(result);
        } catch (error) { return Promise.reject(new Error(String(error))); }
      },
    },
    event: {
      async listen(name, callback) {
        if (!handlers.has(name)) handlers.set(name, new Set());
        handlers.get(name).add(callback);
        return () => handlers.get(name)?.delete(callback);
      },
    },
    window: { getCurrentWindow: () => ({ show: async () => {} }) },
  };
  window.__hexMobileStatus = (connected, message) => emit('link', { connected, port: message || 'Bluetooth', problem: connected ? null : message || null });
})();
