#!/usr/bin/env python3
"""Verify xnu-headers patch classification, payload-base decoupling, and boot_args.json."""
import json
from pathlib import Path
import sys
import tomllib
import unittest

BOARD_ROOT = Path(__file__).resolve().parents[2]
PROFILE_DIR = BOARD_ROOT / 'profiles/nuwa-ios18'
sys.path.insert(0, str(PROFILE_DIR))
from xnu_header_patches import classify_xnu_patches  # noqa: E402


class TestXnuHeadersSplit(unittest.TestCase):
    def setUp(self):
        self.profile = json.loads((PROFILE_DIR / 'profile.json').read_text(encoding='utf-8'))
        self.nodes = self.profile['nodes']
        self.header_patches, self.c_only_patches = classify_xnu_patches(BOARD_ROOT / 'patches/xnu-11417')

    def test_xnu_headers_inputs_match_classifier(self):
        self.assertIn('xnu-headers', self.nodes)
        inputs = self.nodes['xnu-headers']['inputs']
        patch_inputs = {
            item['path'] for item in inputs
            if isinstance(item, dict) and isinstance(item.get('path'), str)
            and item['path'].startswith('patches/xnu-11417')
        }
        self.assertNotIn('patches/xnu-11417', patch_inputs,
                         'xnu-headers must not depend on the whole patches/xnu-11417 directory')
        expected = {f'patches/xnu-11417/{p.name}' for p in self.header_patches}
        c_only = {f'patches/xnu-11417/{p.name}' for p in self.c_only_patches}
        self.assertEqual(patch_inputs, expected)
        self.assertFalse(patch_inputs & c_only, 'pure .c patches must never be in xnu-headers inputs')
        self.assertGreater(len(c_only), 0)

    def test_downstream_nodes_depend_on_xnu_headers_not_xnu_objects(self):
        for name in ('upstream-archives', 'board-storage', 'board-bootprogress', 'board-display'):
            node_deps = {item['node'] for item in self.nodes[name]['inputs'] if 'node' in item}
            self.assertIn('xnu-headers', node_deps, f'{name} must depend on xnu-headers')
            self.assertNotIn('xnu-objects', node_deps, f'{name} must not depend on xnu-objects')
        kl_deps = {item['node'] for item in self.nodes['kernel-link']['inputs'] if 'node' in item}
        self.assertIn('xnu-objects', kl_deps)

    def test_payload_base_decoupled_from_dynamic_inputs(self):
        self.assertIn('payload-base', self.nodes)
        self.assertIn('vendor_boot', self.nodes)
        pb_inputs = self.nodes['payload-base']['inputs']
        pb_nodes = {item['node'] for item in pb_inputs if 'node' in item}
        pb_paths = {item.get('path') for item in pb_inputs if isinstance(item, dict)}
        self.assertFalse(pb_nodes, 'payload-base must not depend on dynamic build nodes')
        for forbidden in ('profiles/nuwa-ios18/boot_args.json', 'board.toml', 'dts/nuwa.dts'):
            self.assertNotIn(forbidden, pb_paths)
        for required in (
            '.cache/ios18-runtime/data.dbr',
            '.cache/ios18-runtime/gpuaddon.bin',
            '.cache/ios18-runtime/owner-trust.bundle',
        ):
            self.assertIn(required, pb_paths)

        vb_inputs = self.nodes['vendor_boot']['inputs']
        vb_nodes = {item['node'] for item in vb_inputs if 'node' in item}
        vb_paths = {item.get('path') for item in vb_inputs if isinstance(item, dict)}
        for req_node in ('payload-base', 'prelink', 'board-storage'):
            self.assertIn(req_node, vb_nodes)
        self.assertIn('profiles/nuwa-ios18/boot_args.json', vb_paths)

        # Static large assets must only be inputs to payload-base.
        for node_name, node in self.nodes.items():
            if node_name == 'payload-base':
                continue
            paths = {item.get('path') for item in node['inputs'] if isinstance(item, dict)}
            for asset in (
                '.cache/ios18-runtime/gpuaddon.bin',
                '.cache/ios18-runtime/owner-trust.bundle',
            ):
                self.assertNotIn(asset, paths, f'{asset} must only be an input of payload-base')

    def test_boot_args_json_matches_board_toml(self):
        board = tomllib.loads((BOARD_ROOT / 'board.toml').read_text(encoding='utf-8'))
        ba = json.loads((PROFILE_DIR / 'boot_args.json').read_text(encoding='utf-8'))
        self.assertEqual(ba['kernel_args'], board['payload']['kernel_args'])
        joined = ' '.join(ba['kernel_args'])
        self.assertLess(len(joined), 608)


if __name__ == '__main__':
    unittest.main()
