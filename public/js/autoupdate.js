// Auto-update: cek /version.json berkala; bila ada deploy baru, muat ulang halaman.
(function () {
  var cur = null, INTERVAL = 60000, busy = false;
  function check() {
    if (busy) return; busy = true;
    fetch('/version.json?_=' + Date.now(), { cache: 'no-store' })
      .then(function (r) { return r.ok ? r.json() : null; })
      .then(function (j) {
        if (!j || !j.v) return;
        if (cur === null) { cur = j.v; return; }
        if (j.v !== cur) { cur = j.v; apply(); }
      })
      .catch(function () {})
      .then(function () { busy = false; });
  }
  function apply() {
    var el = document.createElement('div');
    el.textContent = 'Versi baru tersedia, memuat ulang…';
    el.style.cssText = 'position:fixed;left:50%;bottom:20px;transform:translateX(-50%);background:#0f3d4a;color:#fff;padding:10px 18px;border-radius:12px;font:600 14px system-ui,sans-serif;z-index:99999;box-shadow:0 6px 24px rgba(0,0,0,.25)';
    document.body.appendChild(el);
    setTimeout(function () { location.reload(); }, 1200);
  }
  check();
  setInterval(check, INTERVAL);
  document.addEventListener('visibilitychange', function () { if (!document.hidden) check(); });
  window.addEventListener('focus', check);
})();
