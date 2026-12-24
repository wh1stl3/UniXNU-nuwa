#!/usr/bin/env python3
"""Shared private-copy patching helper for ShengHidInput (board-display & kernel-link only)."""
from stage_common import BOARD_ROOT, apply_patch_in_private_dir, sync_private_copy


def prepare_sheng_hid_input(ctx) -> None:
    target = ctx.tree / 'drivers/ShengHidInput'
    sync_private_copy(BOARD_ROOT / 'drivers/ShengHidInput', target)
    apply_patch_in_private_dir(
        target,
        BOARD_ROOT / 'patches/components/ShengHidInput-nuwa-edge.patch',
        'NativeHidInput.cpp',
        'kEdgeX=48*65536/1440,kEdgeY=48*65536/3200',
    )
    apply_patch_in_private_dir(
        target,
        BOARD_ROOT / 'patches/components/ShengHidInput-nuwa-nokbd.patch',
        'NativeHidInput.cpp',
        '0x05,0x0c,0x09,0x01,0xa1,0x01,0x85,0x02',
    )
