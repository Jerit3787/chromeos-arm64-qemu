export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
U=tpmtest@example.com; F=/var/pintest; q() { cryptohome "$@" 2>&1; }
err() { grep -aoE 'error: [A-Z_]*[A-Z0-9_]+|time_available_in: [0-9]+|primary_action: [A-Z_]+|authenticated: [a-z]+|possible_action[s]*: [A-Z_]+' | sort -u | tr '\n' ' '; echo; }
sess() { q --action=start_auth_session --user=$U | grep -aoE 'auth_session_id: *[0-9A-Fa-f]+' | head -1 | awk '{print $2}'; }
if [ "$1" = make ]; then
  echo "pw$(od -An -N8 -tx8 /dev/urandom | tr -d ' ')" > $F.pw; od -An -N3 -tu4 /dev/urandom | tr -d ' ' > $F.pin; chmod 600 $F.*
  S=$(sess); q --action=create_persistent_user --auth_session_id=$S | err; q --action=prepare_persistent_vault --auth_session_id=$S | err
  echo -n "add password: "; q --action=add_auth_factor --auth_session_id=$S --key_label=pw --password="$(cat $F.pw)" | tail -1
  echo -n "add PIN: "; q --action=add_auth_factor --auth_session_id=$S --key_label=pin --pin="$(cat $F.pin)" | tail -1
  q --action=unmount | tail -1
fi
try() { S=$(sess); echo -n "$1: "; q --action=authenticate_auth_factor --auth_session_id=$S --key_label=$2 $3 | tail -1; }
if [ "$1" = lock ]; then for i in 1 2 3 4 5 6; do try "wrong PIN $i" pin --pin=0000; done; fi
[ "$1" = clean ] && { q --action=remove --force --user=$U | tail -1; rm -f $F.*; exit; }
try "right PIN" pin --pin="$(cat $F.pin)"
[ "$1" = pw ] && { try "password" pw --password="$(cat $F.pw)"; try "right PIN" pin --pin="$(cat $F.pin)"; }
sync
