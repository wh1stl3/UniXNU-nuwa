#!/usr/bin/env node
// Read a captured flattened device tree; never infer references from arbitrary cells.
const fs = require('fs'), crypto = require('crypto');
const file = process.argv[2];
if (!file) throw Error('usage: node scripts/nuwa-fdt-resources.js <captured-fdt>');
const b = fs.readFileSync(file), u = o => b.readUInt32BE(o);
if (u(0) !== 0xd00dfeed || u(4) > b.length) throw Error('invalid FDT header');
const struct = u(8), strings = u(12), end = struct + u(36);
const nodes = [], stack = [];
let p = struct;
const cstr = at => { const e = b.indexOf(0, at); if (e < 0) throw Error('unterminated string'); return b.toString('utf8', at, e); };
while (p < end) {
  const token = u(p); p += 4;
  if (token === 1) {
    const name = cstr(p); p = (p + Buffer.byteLength(name) + 4) & ~3;
    const parent = stack.at(-1), path = parent ? (parent.path === '/' ? '/' : parent.path + '/') + name : '/';
    const n = {path, parent, props: new Map()}; nodes.push(n); stack.push(n);
  } else if (token === 2) stack.pop();
  else if (token === 3) {
    const len = u(p), name = cstr(strings + u(p + 4)); p += 8;
    stack.at(-1).props.set(name, b.subarray(p, p + len)); p = (p + len + 3) & ~3;
  } else if (token === 4) continue;
  else if (token === 9) break;
  else throw Error(`bad FDT token ${token} at ${p - 4}`);
}
const cells = v => { if (v.length % 4) throw Error('not cells'); return Array.from({length:v.length / 4}, (_, i) => v.readUInt32BE(i * 4)); };
const str = v => v ? v.toString('utf8').replace(/\0+$/, '').replace(/\0/g, ', ') : '';
const hx = n => '0x' + n.toString(16);
const ph = new Map();
for (const n of nodes) for (const k of ['phandle', 'linux,phandle']) {
  const v = n.props.get(k); if (v && v.length === 4) { const id = v.readUInt32BE(); if (ph.has(id) && ph.get(id) !== n) throw Error('duplicate phandle ' + hx(id)); ph.set(id, n); }
}
const specs = {clocks:'#clock-cells', resets:'#reset-cells', iommus:'#iommu-cells', phys:'#phy-cells', 'power-domains':'#power-domain-cells', 'interconnects':'#interconnect-cells', 'interrupts-extended':'#interrupt-cells', dmas:'#dma-cells'};
function kind(k) {
  if (specs[k]) return specs[k];
  if (k === 'gpios' || (!k.includes(',') && k.endsWith('-gpios'))) return '#gpio-cells';
  if (k.endsWith('-supply')) return 'supply';
  return null;
}
function refs(n, k, v) {
  const type = kind(k), out = [];
  let a; try { a = cells(v); } catch { return [{error:'not a whole number of cells', raw:v.toString('hex')}]; }
  let i = 0;
  while (i < a.length) {
    const id = a[i++], provider = ph.get(id);
    if (!provider) { out.push({error:`unresolved phandle ${hx(id)} at cell ${i-1}; remaining ${a.slice(i).map(hx).join(' ')}`}); break; }
    let count = 0;
    if (type !== 'supply') {
      const c = provider.props.get(type);
      if (!c || c.length !== 4) { out.push({error:`${provider.path} lacks valid ${type}; remaining ${a.slice(i).map(hx).join(' ')}`}); break; }
      count = c.readUInt32BE();
    }
    if (i + count > a.length) { out.push({error:`truncated args for ${provider.path}: need ${count}, have ${a.length-i}`}); break; }
    out.push({provider, args:a.slice(i, i+count)}); i += count;
  }
  return out;
}
function irq(n, v) {
  let owner = n, ip;
  while (owner && !(ip = owner.props.get('interrupt-parent'))) owner = owner.parent;
  if (!ip || ip.length !== 4) return [{error:'no valid inherited interrupt-parent'}];
  const provider = ph.get(ip.readUInt32BE());
  if (!provider) return [{error:`unresolved interrupt-parent ${hx(ip.readUInt32BE())}`}];
  const c = provider.props.get('#interrupt-cells');
  if (!c || c.length !== 4 || !c.readUInt32BE()) return [{error:`${provider.path} lacks valid #interrupt-cells`}];
  let a; try { a = cells(v); } catch { return [{error:'interrupts not whole cells'}]; }
  const count = c.readUInt32BE(), result = [];
  while (a.length >= count) result.push({provider, args:a.splice(0,count)});
  if (a.length) result.push({error:'truncated interrupt specifier ' + a.map(hx).join(' ')});
  return result;
}
// Selection is by node name/path or compatible, not arbitrary numeric values.
const match = /ufs|ufshc|mdss|display|dsi|panel|touch|fts|goodix|novatek|synaptics|usb|dwc3|gpu|kgsl|adreno|dsp|audio|sound|codec|wcd|swr|lpass|cpu@|cpus|q6/i;
const roots = nodes.filter(n => match.test(n.path + ' ' + str(n.props.get('compatible'))));
const seen = new Set(), queue = roots.map(n => [n, 'selected']), lines = [];
const esc = s => String(s).replace(/\|/g, '\\|').replace(/\n/g, ' ');
lines.push('# nuwa captured FDT resource references', '', `Input SHA-256: \`${crypto.createHash('sha256').update(b).digest('hex')}\`; bytes: ${b.length}.`, '',
  'Reproduce: `node scripts/nuwa-fdt-resources.js out/20261126-recovery-readonly/recovery/fdt.bin > docs/nuwa-fdt-resources-20261126.md`', '',
  'Captured recovery FDT, not evidence of runtime enablement or current iOS state. Node selection is name/compatible matching; provider traversal follows only explicitly recognized binding properties. Values are raw cells, not semantic clock/reset IDs. Absent properties are not inferred. IRQ specifiers are raw, including interrupt-parent inheritance; interrupt-map translation is not performed.', '',
  '| Node / selection | Property | Provider path and raw argument cells / issue |', '|---|---|---|');
while (queue.length) {
  const [n, why] = queue.shift(); if (seen.has(n.path)) continue; seen.add(n.path);
  const info = [`compatible=${str(n.props.get('compatible')) || '(none)'}`, `status=${str(n.props.get('status')) || '(absent)'}`];
  const reg = n.props.get('reg'); if (reg) info.push('reg raw=' + (reg.length % 4 ? reg.toString('hex') : cells(reg).map(hx).join(' ')));
  lines.push(`| \`${esc(n.path)}\` (${why}) | node | ${esc(info.join('; '))} |`);
  for (const [k,v] of n.props) {
    if (k.includes(',') && (k.endsWith('-gpio') || k.endsWith('-gpios'))) {
      lines.push(`| \`${esc(n.path)}\` | \`${esc(k)}\` | UNDECODED vendor property (binding required), raw=0x${v.toString('hex')} |`);
      continue;
    }
    if (!kind(k) && k !== 'interrupts') continue;
    const r = k === 'interrupts' ? irq(n,v) : refs(n,k,v);
    if (!r.length) lines.push(`| \`${esc(n.path)}\` | \`${esc(k)}\` | empty |`);
    for (const x of r) {
      let value;
      if (x.error) value = 'UNDECODED: ' + x.error;
      else { value = `\`${esc(x.provider.path)}\` args=[${x.args.map(hx).join(', ')}]`; queue.push([x.provider, 'provider']); }
      lines.push(`| \`${esc(n.path)}\` | \`${esc(k)}\` | ${esc(value).replace(/\\`/g,'`')} |`);
    }
  }
}
lines.push('', '## Limits and recovery gaps', '', '- This table does not decode vendor-specific references, `interrupt-map`, clock ID names, pinctrl, assigned-clock variants or resource sequencing. Consult the exact kernel binding and provider driver before interpreting raw cells.', '- A missing provider or `#*-cells` requires the corresponding full live FDT and matching kernel binding/driver sources; a runtime-only overlay may require a separately captured live `/sys/firmware/devicetree/base` tree.', '- Recovery can supplement actual driver binding, clock/regulator/debugfs and interrupt counters where exported; those are runtime observations, not substitutes for FDT wiring. No device access was performed to produce this table.');
lines.push('', '## Recovery passive supplement (2026-11-26; self-checked)', '',
  'The static FDT table above is generated offline. A separate, subsequently authorized passive capture used `scripts/nuwa-recovery-resource-snapshot.js`; the unique adb recovery nuwa gate, qcom identity and existing root were checked. No serial is recorded. No mount, device write, hardware register access, firmware, user or key data was requested.',
  '',
  '| Source | Result |',
  '|---|---|',
  '| New symlink snapshot | `panel0-backlight/device` has driver `/sys/bus/platform/drivers/msm_drm` and of_node `/soc/qcom,mdss_mdp@ae00000`; this does not identify the panel. |',
  '| New symlink snapshot | `/sys/bus/platform/devices/a600000.dwc3` binds `dwc3`, of_node `/soc/ssusb@a600000/dwc3@a600000`. USB audio QMI driver and of_node also present. No additional USB PHY binding appeared in the limited platform name match; this is not a full bus enumeration. |',
  '| New mountinfo check | No debugfs mount was present in this process namespace. Existing debugfs clock/regulator summaries unavailable; not mounted or probed. No assumption about rates, regulator voltages or enable state. |',
  '| Reused `recovery/bindings.txt` | UFS `ufshcd-qcom`, UFS PHY `ufs_qcom_phy_qmp_v4_kalama`, DSI `drm_dsi_ctrl`/`dsi_phy`, display `msm-dsi-display`, USB wrapper `msm-dwc3`, ADSP/CDSP `qcom_q6v5_pas`; GPU core driver link unresolved. |',
  '| Reused `recovery/display-input.txt` and previous observation | input7 `fts` binds SPI `fts`; its of_node was separately observed as `/soc/qcom,qupv3_1_geni_se@ac0000/spi@a90000/fts@0`. input2 `uinput-goodix` has no observed driver/of_node. |',
  '| Reused `recovery/interrupts.txt` | Historical Linux IRQ 32 `ufshcd`, 242 `msm_drm`, 294 `dwc3`, 322 `xiaomi_tpfts`; `q6v5` watchdog and IPC rows also present. These are historical counters, not freshly sampled and not proof of DT-to-IRQ translation. No KGSL-named row found. |',
  '',
  'Raw local index `out/20261126-recovery-readonly/recovery/resource-supplement-SHA256SUMS` covers the new snapshot and the reused binding/IRQ/input sources; local `out/` remains untracked. The earlier observation contains input7 of_node, not the new snapshot. Previously captured bindings, IRQs, FDT and input data were not reread from the device. Actual panel identity, GPU binding, USB PHY binding beyond prior repeater, and clock/regulator summaries remain unavailable or unconfirmed. These recovery results do not establish XNU runtime behavior.');
process.stdout.write(lines.join('\n') + '\n');
