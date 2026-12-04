#!/usr/bin/env node
// Fixed, passive symlink inventory; does not read device attributes or mount filesystems.
const cp = require('child_process'), fs = require('fs'), crypto = require('crypto');
const [serial, dest] = process.argv.slice(2);
if (!serial || !dest || !/^[A-Za-z0-9._:-]+$/.test(serial)) throw Error('usage: node scripts/nuwa-recovery-resource-snapshot.js SERIAL OUTPUT');
const run = (...args) => cp.execFileSync('adb', args, {encoding:'utf8', timeout:30000, maxBuffer:1048576});
const adb = run('devices', '-l').split(/\r?\n/).filter(x => /^\S+\s+(device|recovery|sideload|unauthorized|offline)\b/.test(x));
if (adb.length !== 1 || !adb[0].startsWith(serial + ' ') || !/\srecovery\s/.test(adb[0]) || !/\bdevice:nuwa\b/.test(adb[0])) throw Error('unique nuwa recovery gate failed');
const fastboot = cp.execFileSync('fastboot', ['devices'], {encoding:'utf8', timeout:30000});
if (fastboot.trim()) throw Error('fastboot device present; uniqueness cannot be established');
const identity = run('-s', serial, 'shell', '-T', 'getprop ro.product.device; getprop ro.boot.hardware; id -u').replace(/\r/g,'').trim().split('\n');
if (identity.join('\n') !== 'nuwa\nqcom\n0') throw Error('identity/root gate failed');
const command = `for d in /sys/class/backlight/* /sys/bus/platform/devices/*usb* /sys/bus/platform/devices/*dwc*; do
 [ -e "$d" ] || continue
 case "$d" in *a600000.ssusb|*a704000.qcom,usbbam|*eusb2-repeater*) continue;; esac
 echo "DEVICE $d"
 for x in "$d/driver" "$d/of_node" "$d/device/driver" "$d/device/of_node"; do
  if [ -L "$x" ]; then printf '%s -> ' "$x"; readlink -f "$x"; fi
 done
done
echo 'DEBUGFS_MOUNTS'
grep ' - debugfs ' /proc/self/mountinfo || true
echo 'END'`;
const data = run('-s', serial, 'shell', '-T', command).replace(/\r/g,'');
if (!data.endsWith('END\n')) throw Error('incomplete snapshot');
fs.writeFileSync(dest, data, {flag:'wx'});
console.log(`bytes=${Buffer.byteLength(data)} sha256=${crypto.createHash('sha256').update(data).digest('hex')}`);
