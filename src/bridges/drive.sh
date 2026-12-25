# WSmacOS © 2026 Marek Wesołowski - wesmar
# The files of the user for Windows: macOS's own server for SMB, for as long as this script runs.
#   drive <name of the share>
# The first line on stdin is the key for it (see below). Writes "at <address> <user>" when the server is ready, "leaves"
# when macOS begins to turn off or to restart, and "at ..." again when somebody takes that back; "note: ..." is for the
# log, any other line is an error. When stdin ends, everything is as it was before. Without a key: only makes it so,
# after a macOS that was turned off while the drive was there.
share=$1 kept=/private/var/db/wsmacos.drive
IFS= read -r key
exec 3<&0  # a command in the background loses its stdin

[ -x /usr/bin/osascript ] || exit  # Recovery
user=$(stat -f %Su /dev/console)
[ "$user" != root ] && id "$user" > /dev/null 2>&1 || user=$(id -un 501) || exit
home=$(dscl . -read "/Users/$user" NFSHomeDirectory | sed 's/^NFSHomeDirectory: //')

account() { KEY=$1 osascript -l JavaScript - "$user" "$kept" 2>&1 > /dev/null <<'JS'
// <user> <file>, KEY in the environment: gives the account a key for SMB beside the password of the user, which stays what it is.
// KEY is the MD4 of a password, in Base64. When it is empty, what was there before comes back; `file` keeps that meanwhile.
ObjC.import("OpenDirectory");
const KEYS = "dsAttrTypeNative:KerberosKeys", RC4 = 23;  // Kerberos knows such a key under this number, and there the server looks

const error = $();
const checked = (value, what) => { if (value.isNil ? value.isNil() : !value) throw new Error(what + ": " + (error.isNil() ? "refused" : error.localizedDescription.js)); return value; };
const data = base64 => $.NSData.alloc.initWithBase64EncodedStringOptions(base64, 0);
const bytesOf = one => { const text = atob64(ObjC.unwrap(one.base64EncodedStringWithOptions(0))); return text; };
const LETTERS = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
function atob64(text) {
    const out = []; let bits = 0, have = 0;
    for (const c of text) { const v = LETTERS.indexOf(c); if (v < 0) continue; bits = (bits << 6 | v) & 0xFFFFFF; have += 6; if (have >= 8) { have -= 8; out.push(bits >> have & 255); } }
    return out;
}
function btoa64(bytes) {
    let out = "";
    for (let i = 0; i < bytes.length; i += 3) {
        const n = bytes[i] << 16 | (bytes[i + 1] || 0) << 8 | (bytes[i + 2] || 0);
        out += LETTERS[n >> 18] + LETTERS[n >> 12 & 63] + (i + 1 < bytes.length ? LETTERS[n >> 6 & 63] : "=") + (i + 2 < bytes.length ? LETTERS[n & 63] : "=");
    }
    return out;
}

// DER: { tag, content bytes }
function read(bytes) {
    const all = [];
    for (let at = 0; at < bytes.length;) {
        const tag = bytes[at++]; let size = bytes[at++];
        if (size & 128) { let count = size & 127; size = 0; while (count--) size = size * 256 + bytes[at++]; }
        if (at + size > bytes.length) throw new Error("KerberosKeys: not DER");
        all.push([tag, bytes.slice(at, at += size)]);
    }
    return all;
}
function write(all) {
    return all.flatMap(([tag, content]) => {
        const size = []; for (let n = content.length; n; n >>= 8) size.unshift(n & 255);
        return [tag, ...(content.length < 128 ? [content.length] : [128 + size.length, ...size]), ...content];
    });
}
// The set of keys with `key` (bytes, or null: without one) as the one of RC4; gives also the one that was there.
function withKey(bytes, key) {
    const set = read(bytes), fields = read(set[0][1]), list = fields.find(f => f[0] === 0xA0), sequence = read(list[1]);
    let before = null;
    const keys = read(sequence[0][1]).filter(entry => {
        const one = read(read(read(entry[1]).find(f => f[0] === 0xA1)[1])[0][1]);
        if (read(one[0][1])[0][1].reduce((n, b) => n * 256 + b, 0) !== RC4) return true;
        before = read(one[1][1])[0][1];
        return false;
    });
    if (key) keys.push([0x30, write([[0xA1, write([[0x30, write([[0xA0, [2, 1, RC4]], [0xA1, write([[4, key]])]])]])]])]);
    sequence[0][1] = write(keys); list[1] = write(sequence); set[0][1] = write(fields);
    return [write(set), before];
}

function run([user, file]) {
    const files = $.NSFileManager.defaultManager, node = checked($.ODNode.nodeWithSessionTypeError($.ODSession.defaultSession, 0x2201, error), "node");
    const same = (a, b) => !!a && !!b && a.join() === b.join();
    const account = name => {
        const record = checked(node.recordWithRecordTypeNameAttributesError("dsRecTypeStandard:Users", name, $(), error), name);
        const all = record.valuesForAttributeError(KEYS, error), keys = all.isNil() || !all.count ? null : bytesOf(all.objectAtIndex(0));
        return { key: keys && withKey(keys, null)[1], none: !keys, set: key => checked(record.setValueForAttributeError(data(btoa64(withKey(keys, key)[0])), KEYS, error), KEYS) };
    };
    const ours = atob64(ObjC.unwrap($.NSProcessInfo.processInfo.environment.objectForKey("KEY")));

    const kept = $.NSString.stringWithContentsOfFileEncodingError(file, 4, error), was = kept.isNil() ? null : JSON.parse(kept.js);
    if (was && !same(was.ours, ours)) {
        let one = null;
        try { one = account(was.user); } catch {}  // removed since
        if (one && same(one.key, was.ours)) one.set(was.rc4);  // else the user has a new password since
        files.removeItemAtPathError(file, error);
    }
    if (!ours.length) return "";
    if (ours.length !== 16) throw new Error("the key has a wrong size");
    const one = account(user);
    if (one.none || same(one.key, ours)) return "";  // macOS makes the keys when the user logs in for the first time
    checked(files.createFileAtPathContentsAttributes(file, $(JSON.stringify({ user, ours, rc4: one.key })).dataUsingEncoding(4), $({ NSFilePosixPermissions: 0o600 })), file);
    one.set(ours);
    return "";
}
JS
}

finish() {
    trap '' TERM
    sharing -r "$record" > /dev/null 2>&1
    [ -z "$extra" ] || ifconfig "$card" -alias $extra
    pkill -u "$user" -f 'logout" [+] how'  # the listener below
    kill $(jobs -p) 2> /dev/null  # the first process of each
    wait
    account  # when nobody is left who would give the key again
    exit
}

record=WSmacOS
extra=
[ -n "$key" ] || [ -e "$kept" ] || exit
[ -n "$key" ] || finish
sharing -r "$record" > /dev/null 2>&1  # when macOS was cut off the last time
trap finish TERM
# macOS makes the keys of the account anew at the first login of the user and with a new password: ours has to follow.
notifyutil -w com.apple.system.DirectoryService.InvalidateCache.user | while read -r news; do account "$key"; done &
account "$key" && sharing -a "$home" -n "$record" -S "$share" -s 001 -g 000 || finish

# The server runs already when the user has switched on "File Sharing".
if ! launchctl print system/com.apple.smbd > /dev/null 2>&1; then
    # Early in a start macOS still settles its own settings for SMB, and a server that begins just then ends again at once.
    ( trap 'kill $!; exit' TERM; while :; do /usr/sbin/smbd -ports 445 > /dev/null & wait $!; echo "note: smbd ended with $?"; sleep 1; done ) &
fi

# Waits for the network; there may be none.
scutil -w State:/Network/Global/IPv4 -t 120 > /dev/null || { echo "macOS has no network"; finish; }
card=$(route -n get default | sed -n 's/^ *interface: //p')

# An address of its own for each start, in the network of Windows and macOS alone. Windows remembers an address whose server
# went away: for half a minute it is not even asked, and as long as a program holds a file open the old password is used.
number() { local IFS=.; set -- $1; echo $(( $1 << 24 | $2 << 16 | $3 << 8 | $4 )); }
address=$(ipconfig getifaddr "$card") own=$(number "$address")
mask=$(number "$(ipconfig getoption "$card" subnet_mask)") gateway=$(number "$(route -n get default | sed -n 's/^ *gateway: //p')")
hosts=$(( (~mask & 0xFFFFFFFF) - 1 ))
if [ $hosts -gt 100 ]; then
    while n=$(( own & mask | (RANDOM << 15 | RANDOM) % hosts + 1 )); [ $n = $own ] || [ $n = $gateway ]; do :; done
    extra=$(( n >> 24 )).$(( n >> 16 & 255 )).$(( n >> 8 & 255 )).$(( n & 255 ))
    if ifconfig "$card" alias $extra netmask 255.255.255.255; then address=$extra; else extra=; fi
fi
for (( i = 0; ; i++ )); do
    nc -z "$address" 445 2> /dev/null && break
    [ $i -lt 100 ] || { echo "smbd does not answer"; finish; }
    sleep 0.2
done
echo "at $address $user"

# Turning off, macOS ends all services within half a second, too fast to clean up here: the next start does it. It stays on
# when somebody clicks Cancel or a program does not end, which only the session of the user is told.
stays='ObjC.import("stdlib");
    ["Cancelled", "Interrupted"].forEach(how => $.NSDistributedNotificationCenter.defaultCenter.addObserverForNameObjectQueueUsingBlock("com.apple.logout" + how, $(), $(), () => $.exit(0)));
    $.NSRunLoop.currentRunLoop.run;'
window=com.apple.system.loginwindow uid=$(id -u "$user")
notifyutil -w $window.shutdownInitiated -w $window.restartinitiated | while read -r news; do
    echo leaves
    [ -z "$(jobs -rp)" ] || continue  # still listening
    launchctl asuser "$uid" sudo -u "$user" osascript -l JavaScript -e "$stays" > /dev/null 2>&1 && echo "at $address $user" &
done &

cat <&3 > /dev/null &  # `wait` lets a signal through, a command in the foreground does not
wait $!
finish
