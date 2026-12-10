// Dijalankan otomatis sebelum `firebase deploy` (predeploy hook).
// Menulis public/version.json berisi ID build unik; klien membandingkannya.
const fs = require('fs'), path = require('path');
const out = path.join(__dirname, '..', 'public', 'version.json');
fs.writeFileSync(out, JSON.stringify({ v: Date.now().toString(36) }) + '\n');
console.log('version.json ->', fs.readFileSync(out, 'utf8').trim());
