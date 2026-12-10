#!/bin/sh
# Menyiapkan notifikasi HP (Web Push): kunci VAPID -> secret Supabase, kunci public -> public/js/push.js,
# lalu deploy Edge Function notify.  Pemakaian:  sh setup_notify.sh "email@tim"
set -e
[ -z "$1" ] && { echo "Pemakaian: sh setup_notify.sh \"email@tim\""; exit 1; }
cd "$(dirname "$0")/.."
REF=bhiooolzolqbddozzbqx
KEYS=$(npx -y web-push generate-vapid-keys --json)
PUB=$(printf '%s' "$KEYS" | python3 -c 'import sys,json;print(json.load(sys.stdin)["publicKey"])')
PRIV=$(printf '%s' "$KEYS" | python3 -c 'import sys,json;print(json.load(sys.stdin)["privateKey"])')
npx supabase secrets set --project-ref $REF VAPID_PUBLIC_KEY="$PUB" VAPID_PRIVATE_KEY="$PRIV" VAPID_SUBJECT="mailto:$1"
python3 - "$PUB" <<'E'
import sys, re
p = '../../public/js/push.js'
s = open(p).read()
s = re.sub(r'export const VAPID_PUBLIC_KEY = ".*";', f'export const VAPID_PUBLIC_KEY = "{sys.argv[1]}";', s)
open(p, 'w').write(s)
print("kunci public ditulis ke public/js/push.js")
E
npx supabase functions deploy notify --project-ref $REF --no-verify-jwt --use-api
echo "Cek (harus {\"error\":\"login diperlukan\"}):"
curl -s -X POST https://$REF.supabase.co/functions/v1/notify; echo
