#!/usr/bin/env python3
"""Offline AIR intrinsic and module coverage analyzer for 20H392 vs metal2vulkan / AirNir.

Reads GPU-A static extraction artifacts under out/nuwa-metal-20h392-20261214/ (strictly
read-only) and intersects all 1,017 distinct air.* intrinsics and 16,903 decoded AIR modules
against the metal2vulkan AIR decoder/lowering grammar (steelbrain/metal2vulkan@624bab3918de +
UniXNU AdrenoMetal bridge patches 0001..0030) and the experimental kits/AirNir compiler.
"""

from __future__ import annotations

import argparse
from collections import Counter, defaultdict
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import struct
import sys
from typing import Any

PINNED_M2V_COMMIT = "624bab3918de5b978e1101517abca2b4fa426565"
EXPECTED_PATCH_COUNT = 30

ELEMS = frozenset({"i1", "i8", "i16", "i32", "i64", "f16", "bf16", "f32"})
INT_ELEMS = frozenset({"i8", "i16", "i32", "i64"})
FLOAT_ELEMS = frozenset({"f16", "bf16", "f32"})

FLOAT_STEMS = frozenset({
    "fabs", "sqrt", "rsqrt", "exp", "exp2", "exp10", "log", "log2", "log10",
    "sin", "cos", "tan", "asin", "acos", "atan", "sinh", "cosh", "tanh",
    "asinh", "acosh", "atanh", "sinpi", "cospi", "tanpi", "floor", "ceil",
    "round", "rint", "trunc", "fract", "sign", "saturate", "fmin", "fmax",
    "min", "max", "pow", "powr", "fmod", "atan2", "fma", "mix", "clamp",
    "fmin3", "fmax3", "fmedian3", "ldexp", "dot", "sincos", "frexp",
})
SIGNED_INT_STEMS = frozenset({
    "abs", "abs_diff", "min", "max", "clamp", "min3", "max3", "mul_hi",
    "mad_hi", "mad_sat", "add_sat", "sub_sat", "hadd", "rhadd",
    "extract_bits", "insert_bits",
})
INT_STEMS = frozenset({"popcount", "reverse_bits", "bswap", "rotate", "clz", "ctz"})

PACK_FORMATS: dict[str, tuple[int, str]] = {
    "unorm4x8": (4, "i32"),
    "unorm4x8.srgb": (4, "i32"),
    "snorm4x8": (4, "i32"),
    "unorm2x16": (2, "i32"),
    "snorm2x16": (2, "i32"),
    "unorm.rgb10a2": (4, "i32"),
    "snorm.rgb10a2": (4, "i32"),
    "unorm.rg11b10f": (3, "i32"),
    "unorm.rgb9e5": (3, "i32"),
    "unorm.rgb565": (3, "i16"),
}

ALL_T_DIMS = frozenset({
    "1d", "1d_array", "2d", "2d_array", "2d_ms", "2d_ms_array",
    "3d", "cube", "cube_array", "buffer_1d",
})
ALL_D_DIMS = frozenset({"2d", "2d_array", "2d_ms", "2d_ms_array", "cube", "cube_array"})
SAMPLED_D_DIMS = frozenset({
    "2d", "2d_array", "cube", "cube_array",
    "2d_grad", "2d_array_grad", "cube_grad", "cube_array_grad",
})
GATHER_DIMS = frozenset({"2d", "2d_array", "cube", "cube_array"})
LOD_T_DIMS = frozenset({"2d", "2d_array", "3d", "cube", "cube_array"})
LOD_D_DIMS = frozenset({"2d", "2d_array", "cube", "cube_array"})
ATOMIC_T_DIMS = frozenset({"1d", "1d_array", "2d", "2d_array", "3d", "buffer_1d"})

TEX_OPS: list[tuple[str, str, frozenset[str], frozenset[str]]] = [
    ("sample", "Sample", frozenset({
        "1d", "1d_array", "2d", "2d_array", "3d", "cube", "cube_array",
        "2d_grad", "2d_array_grad", "3d_grad", "cube_grad", "cube_array_grad",
    }), SAMPLED_D_DIMS),
    ("sample_compare", "SampleCompare", frozenset(), SAMPLED_D_DIMS),
    ("gather", "Gather", GATHER_DIMS, GATHER_DIMS),
    ("gather_compare", "GatherCompare", frozenset(), GATHER_DIMS),
    ("read", "Read", ALL_T_DIMS, ALL_D_DIMS),
    ("write", "Write", frozenset({
        "1d", "1d_array", "2d", "2d_array", "3d", "cube", "cube_array", "buffer_1d",
    }), frozenset()),
    ("atomic_fetch_add_explicit", "Atomic", ATOMIC_T_DIMS, frozenset()),
    ("atomic_fetch_sub_explicit", "Atomic", ATOMIC_T_DIMS, frozenset()),
    ("atomic_fetch_and_explicit", "Atomic", ATOMIC_T_DIMS, frozenset()),
    ("atomic_fetch_or_explicit", "Atomic", ATOMIC_T_DIMS, frozenset()),
    ("atomic_fetch_xor_explicit", "Atomic", ATOMIC_T_DIMS, frozenset()),
    ("atomic_fetch_min_explicit", "Atomic", ATOMIC_T_DIMS, frozenset()),
    ("atomic_fetch_max_explicit", "Atomic", ATOMIC_T_DIMS, frozenset()),
    ("atomic_min_explicit", "UlongAtomic", ATOMIC_T_DIMS, frozenset()),
    ("atomic_max_explicit", "UlongAtomic", ATOMIC_T_DIMS, frozenset()),
    ("atomic_exchange_explicit", "Atomic", ATOMIC_T_DIMS, frozenset()),
    ("atomic_load_explicit", "Atomic", ATOMIC_T_DIMS, frozenset()),
    ("atomic_store_explicit", "Atomic", ATOMIC_T_DIMS, frozenset()),
    ("atomic_compare_exchange_weak_explicit", "Atomic", ATOMIC_T_DIMS, frozenset()),
    ("fence", "Fence", ALL_T_DIMS, frozenset()),
    ("get_width", "Query", ALL_T_DIMS, ALL_D_DIMS),
    ("get_height", "Query", frozenset({
        "2d", "2d_array", "2d_ms", "2d_ms_array", "3d", "cube", "cube_array",
    }), ALL_D_DIMS),
    ("get_depth", "Query", frozenset({"3d"}), frozenset()),
    ("get_array_size", "Query", frozenset({"1d_array", "2d_array", "2d_ms_array", "cube_array"}),
     frozenset({"2d_array", "2d_ms_array", "cube_array"})),
    ("get_num_mip_levels", "Query", frozenset({
        "1d", "1d_array", "2d", "2d_array", "3d", "cube", "cube_array",
    }), frozenset({"2d", "2d_array", "cube", "cube_array"})),
    ("get_num_samples", "Query", frozenset({"2d_ms", "2d_ms_array"}),
     frozenset({"2d_ms", "2d_ms_array"})),
    ("is_null", "IsNull", ALL_T_DIMS, ALL_D_DIMS),
    ("get_null", "GetNull", ALL_T_DIMS, ALL_D_DIMS),
    ("calculate_clamped_lod", "CalculateLod", LOD_T_DIMS, LOD_D_DIMS),
    ("calculate_unclamped_lod", "CalculateLod", LOD_T_DIMS, LOD_D_DIMS),
    ("write_imageblock_slice_to", "WriteImageblockSlice", frozenset({"2d", "2d_array"}), frozenset()),
]

GROUP_STEMS: dict[str, tuple[str, str, tuple[str, ...]]] = {
    "broadcast": ("Lane", "Any", ("simd", "quad")),
    "broadcast_first": ("Reduce", "Any", ("simd", "quad")),
    "shuffle": ("Lane", "Any", ("simd", "quad")),
    "shuffle_up": ("Lane", "Any", ("simd", "quad")),
    "shuffle_down": ("Lane", "Any", ("simd", "quad")),
    "shuffle_xor": ("Lane", "Any", ("simd", "quad")),
    "shuffle_rotate_down": ("Lane", "Any", ("simd", "quad")),
    "shuffle_rotate_up": ("Lane", "Any", ("simd", "quad")),
    "shuffle_and_fill_up": ("Fill", "Any", ("simd", "quad")),
    "shuffle_and_fill_down": ("Fill", "Any", ("simd", "quad")),
    "sum": ("Reduce", "Any", ("simd", "quad")),
    "min": ("Reduce", "Any", ("simd", "quad")),
    "max": ("Reduce", "Any", ("simd", "quad")),
    "and": ("Reduce", "Int", ("simd", "quad")),
    "or": ("Reduce", "Int", ("simd", "quad")),
    "xor": ("Reduce", "Int", ("simd", "quad")),
    "product": ("Reduce", "Any", ("simd", "quad")),
    "prefix_exclusive_sum": ("Reduce", "Any", ("simd", "quad")),
    "prefix_inclusive_sum": ("Reduce", "Any", ("simd", "quad")),
    "prefix_exclusive_product": ("Reduce", "Any", ("simd", "quad")),
    "prefix_inclusive_product": ("Reduce", "Any", ("simd", "quad")),
    "all": ("Vote", "None", ("simd", "quad")),
    "any": ("Vote", "None", ("simd", "quad")),
    "ballot": ("Ballot", "None", ("simd", "quad")),
    "is_first": ("Predicate", "None", ("simd", "quad")),
    "active_threads_mask": ("Mask", "None", ("simd", "quad")),
}

GLOBAL_BUILTIN_VARS = frozenset({
    "get_global_id", "get_local_id", "get_group_id", "get_local_size",
    "get_global_size", "get_num_groups", "get_dispatch_threads_per_threadgroup",
    "get_local_linear_id", "get_thread_index_in_simdgroup",
    "get_simdgroup_index_in_threadgroup", "get_simdgroups_per_threadgroup",
    "get_dispatch_simdgroups_per_threadgroup", "get_thread_index_in_quadgroup",
    "get_quadgroup_index_in_threadgroup", "get_quadgroups_per_threadgroup",
})

UNDECODED_FEATURE_PREFIXES: tuple[tuple[str, str, str], ...] = (
    ("air.set_intersection_function_table.", "IntersectionFunctionTable",
     "Listed in UNDECODED_FEATURES -> Feature::IntersectionFunctionTable (NotImplemented)"),
    ("air.get_imageblock_samples", "Imageblocks",
     "Listed in UNDECODED_FEATURES -> Feature::Imageblocks (multisample imageblock unsupported)"),
    ("air.get_imageblock_num_colors", "Imageblocks",
     "Listed in UNDECODED_FEATURES -> Feature::Imageblocks (multisample imageblock unsupported)"),
    ("air.get_color_coverage_mask", "Imageblocks",
     "Listed in UNDECODED_FEATURES -> Feature::Imageblocks (multisample imageblock unsupported)"),
    ("air.store.implicit_imageblock.mask.", "Imageblocks",
     "Listed in UNDECODED_FEATURES -> Feature::Imageblocks (masked multisample imageblock store unsupported)"),
)

UNDECODED_UNKNOWN_PREFIXES: tuple[tuple[str, str], ...] = (
    ("air.function_constant_predicate", "Listed in UNDECODED; stays Callee::UnknownIntrinsic"),
    ("air.convert.f.f8e4m3.", "Listed in UNDECODED (FP8 narrowing unmodeled; stays UnknownIntrinsic)"),
    ("air.convert.f.f8e4m3fn.", "Listed in UNDECODED (FP8 narrowing unmodeled; stays UnknownIntrinsic)"),
    ("air.convert.f.f8e5m2.", "Listed in UNDECODED (FP8 narrowing unmodeled; stays UnknownIntrinsic)"),
)

INTERSECT_TOKENS = [
    "intersection_function_buffer",
    "instancing",
    "multi_level_instancing",
    "triangle_data",
    "curve_data",
    "world_space_data",
    "user_data",
    "primitive_motion",
    "instance_motion",
    "extended_limits",
]

PRIORITY_EXACT_PATHS = {
    "quartzcore": "System/Library/Frameworks/QuartzCore.framework/default.metallib",
    "renderbox": "System/Library/PrivateFrameworks/RenderBox.framework/default.metallib",
}

UI_LOCKSCREEN_PREFIXES = (
    "System/Library/Frameworks/QuartzCore.framework/",
    "System/Library/PrivateFrameworks/RenderBox.framework/",
    "System/Library/Frameworks/CoreImage.framework/",
    "System/Library/CoreImage/PortraitFilters.cifilter/",
    "System/Library/PrivateFrameworks/CoreUI.framework/",
    "System/Library/PrivateFrameworks/PridePoster.framework/",
    "System/Library/Frameworks/UIKit.framework/",
    "System/Library/PrivateFrameworks/LocalAuthenticationPrivateUI.framework/",
    "System/Library/PrivateFrameworks/MediaCoreUI.framework/",
    "System/Library/PrivateFrameworks/SiriUICore.framework/",
    "System/Library/PrivateFrameworks/TextInputUI.framework/",
    "System/Library/PrivateFrameworks/ClockKitUI.framework/",
    "System/Library/Extensions/AppleMetalGLRenderer.bundle/",
    "System/Library/VideoProcessors/CCPortrait.bundle/CoreImageKernels.ci.metallib",
)

AIR_NIR_INTRINSICS = frozenset({"air.fma.v2f32", "air.fast_saturate.f32"})


@dataclass(frozen=True)
class IntrinsicClassification:
    """Decoder and lowering classification for a single air.* intrinsic."""

    name: str
    air_family: str
    decode_status: str
    coverage_status: str
    lower_category: str
    condition_or_reason: str
    feature_gate: str | None
    air_nir_supported: bool


def parse_num_ty(token: str) -> tuple[str, int] | None:
    """Parse AIR numeric type token (e.g. 'f32', 'v4f16', 'i1') matching intrinsics/ty.rs."""
    if token.startswith("v"):
        rest = token[1:]
        digits = 0
        while digits < len(rest) and rest[digits].isdigit():
            digits += 1
        if digits == 0 or digits == len(rest):
            return None
        count_str, elem = rest[:digits], rest[digits:]
        if count_str.startswith("0"):
            return None
        lanes = int(count_str)
        if lanes < 2 or elem not in ELEMS:
            return None
        return (elem, lanes)
    return (token, 1) if token in ELEMS else None


def parse_fp8(token: str) -> tuple[int, str] | None:
    """Parse an FP8 vector/scalar type token matching intrinsics/convert.rs."""
    if token.startswith("v"):
        rest = token[1:]
        digits = 0
        while digits < len(rest) and rest[digits].isdigit():
            digits += 1
        if digits == 0 or rest[:digits].startswith("0"):
            return None
        lanes = int(rest[:digits])
        if lanes < 2:
            return None
        fmt = rest[digits:]
    else:
        lanes, fmt = 1, token
    return (lanes, fmt) if fmt in ("f8e4m3", "f8e4m3fn", "f8e5m2") else None


def _parse_addrspace_ptr(token: str) -> tuple[int, str] | None:
    """Parse 'p<space><suffix>' returning (space, suffix)."""
    if not token.startswith("p"):
        return None
    rest = token[1:]
    n = 0
    while n < len(rest) and rest[n].isdigit():
        n += 1
    if n == 0:
        return None
    space = int(rest[:n])
    if space not in (0, 1, 2, 3, 4, 6, 7):
        return None
    return space, rest[n:]


def _parse_intersect(rest: str) -> dict[str, Any] | None:
    """Parse 'intersect[.<tag>]*' matching intrinsics/intersect.rs."""
    if rest == "intersect":
        tags: list[str] = []
    elif rest.startswith("intersect."):
        tags = rest[len("intersect."):].split(".")
    else:
        return None
    seen = set()
    nxt = 0
    for tok in tags:
        if tok not in INTERSECT_TOKENS:
            return None
        at = INTERSECT_TOKENS.index(tok)
        place = at - 1 if at >= 2 else at
        if place < nxt:
            return None
        nxt = place + 1
        seen.add(tok)
    instanced = "instancing" in seen or "multi_level_instancing" in seen
    if ("user_data" in seen and "intersection_function_buffer" not in seen):
        return None
    if ("world_space_data" in seen and not instanced):
        return None
    if ("instance_motion" in seen and not instanced):
        return None
    return {
        "motion": ("primitive_motion" in seen or "instance_motion" in seen),
        "curve": ("curve_data" in seen),
        "fn_buf": ("intersection_function_buffer" in seen),
        "instanced": instanced,
    }


def _parse_simd_matrix(rest: str) -> tuple[str, dict[str, Any]] | None:
    """Parse simdgroup_matrix_{8x8,16x16x16}_* matching intrinsics/matrix.rs."""
    if rest.startswith("simdgroup_matrix_8x8_"):
        toks = rest[len("simdgroup_matrix_8x8_"):].split(".")
        kind = toks[0]
        if kind in ("load", "store") and len(toks) == 3:
            if not toks[1].startswith("v64") or toks[1][3:] not in ("f16", "f32", "bf16"):
                return None
            ptr = _parse_addrspace_ptr(toks[2])
            if not ptr or ptr[0] not in (1, 3) or ptr[1] != toks[1][3:]:
                return None
            return ("8x8", {"kind": kind, "elem": ptr[1], "space": ptr[0]})
        if kind in ("init_diag", "init_filled") and len(toks) == 3:
            if not toks[1].startswith("v64") or toks[1][3:] not in ("f16", "f32", "bf16"):
                return None
            if toks[2] != toks[1][3:]:
                return None
            return ("8x8", {"kind": kind, "elem": toks[2]})
        if kind == "multiply_accumulate" and len(toks) == 5:
            valid_mats = ("f16", "f32", "bf16", "f8e4m3", "f8e4m3fn", "f8e5m2")
            if toks[1][3:] not in ("f16", "f32"):
                return None
            if all(t.startswith("v64") and t[3:] in valid_mats for t in toks[1:]):
                return ("8x8", {"kind": kind, "elem": toks[1][3:]})
        return None
    if rest.startswith("simdgroup_matrix_16x16x16_"):
        toks = rest[len("simdgroup_matrix_16x16x16_"):].split(".")
        if (len(toks) == 7 and toks[0] == "multiply_accumulate"
                and toks[1] == "f" and toks[2] == "f"
                and toks[3] == "v8f32" and toks[6] == "v8f32"):
            return ("16x16x16", {"kind": "mac16"})
        if (len(toks) == 7 and toks[0] == "widening_multiply_accumulate"
                and toks[1] in ("s", "u") and toks[2] in ("s", "u")
                and toks[3] == "v8i32" and toks[4] == "v8i8"
                and toks[5] == "v8i8" and toks[6] == "v8i32"):
            return ("16x16x16", {"kind": "wmac16"})
    return None


def _parse_indirect_command(rest: str) -> tuple[str, str] | None:
    """Parse IndirectCommand intrinsics matching intrinsics/objects.rs."""
    exact_map = {
        "concurrent_dispatch_threadgroups_compute_command": ("Dispatch", "ok"),
        "concurrent_dispatch_threads_compute_command": ("Dispatch", "ok"),
        "set_pipeline_state_compute_command": ("SetComputePipeline", "ok"),
        "set_barrier_compute_command": ("ComputeBarrier", "ok"),
        "clear_barrier_compute_command": ("ComputeBarrier", "ok"),
        "set_threadgroup_memory_length_compute_command": ("SetThreadgroupMemoryLength", "ok"),
        "set_stage_in_region_compute_command": ("SetStageInRegion", "ok"),
        "set_imageblock_size_compute_command": ("SetImageblockSize", "ok"),
        "reset_compute_command": ("ResetComputeCommand", "ok"),
        "copy_compute_command": ("CopyComputeCommand", "ok"),
        "draw_primitives_render_command": ("DrawPrimitives", "ok"),
        "set_pipeline_state_render_command": ("SetRenderPipeline", "ok"),
        "reset_render_command": ("ResetRenderCommand", "ok"),
        "set_barrier_render_command": ("RenderBarrier", "ok"),
        "clear_barrier_render_command": ("RenderBarrier", "ok"),
        "draw_mesh_threadgroups_render_command": ("DrawMesh", "ok"),
        "draw_mesh_threads_render_command": ("DrawMesh", "ok"),
        "set_object_threadgroup_memory_length_render_command": ("SetObjectTgLen", "unsupported"),
        "set_cull_mode_render_command": ("SetRenderState", "unsupported_render_state"),
        "set_depth_bias_render_command": ("SetRenderState", "unsupported_render_state"),
        "set_depth_clip_mode_render_command": ("SetRenderState", "unsupported_render_state"),
        "set_front_facing_winding_render_command": ("SetRenderState", "unsupported_render_state"),
        "set_triangle_fill_mode_render_command": ("SetRenderState", "unsupported_render_state"),
        "set_depth_stencil_state_render_command": ("SetRenderState", "unsupported_render_state"),
    }
    if rest in exact_map:
        return exact_map[rest]
    if "." not in rest:
        return None
    fam, ptr_tok = rest.split(".", 1)
    if fam in (
        "set_kernel_buffer_compute_command",
        "set_vertex_buffer_render_command",
        "set_fragment_buffer_render_command",
        "set_object_buffer_render_command",
        "set_mesh_buffer_render_command",
    ):
        ptr = _parse_addrspace_ptr(ptr_tok)
        if ptr and ptr[0] in (1, 2) and ptr[1] == "i8":
            return ("SetBuffer", "ok")
    if fam == "draw_indexed_primitives_render_command":
        ptr = _parse_addrspace_ptr(ptr_tok)
        if ptr and ptr[0] in (1, 2) and ptr[1] in ("i16", "i32"):
            return ("DrawIndexedPrimitives", "ok")
    if fam == "draw_patches_render_command" and "." in ptr_tok:
        p1, p2 = ptr_tok.split(".", 1)
        a1, a2 = _parse_addrspace_ptr(p1), _parse_addrspace_ptr(p2)
        if a1 and a2 and a1[0] in (1, 2) and a1[1] == "i32" and a2[0] in (1, 2) and a2[1] == "i8":
            return ("DrawPatches", "ok")
    if fam == "draw_indexed_patches_render_command":
        pts = ptr_tok.split(".")
        if len(pts) == 3:
            a = [_parse_addrspace_ptr(x) for x in pts]
            if all(a) and all(x[0] in (1, 2) for x in a) and a[0][1] == "i32" and a[1][1] == "i8" and a[2][1] == "i8":
                return ("DrawIndexedPatches", "ok")
    return None


def _parse_mesh(rest: str) -> str | None:
    """Parse Mesh intrinsics matching intrinsics/mesh.rs."""
    simple = {
        "set_threadgroups_per_grid_mesh_properties", "set_position_mesh",
        "set_point_size_mesh", "set_clip_distance_mesh", "set_index_mesh",
        "set_primitive_culled_mesh", "set_primitive_id_mesh", "set_primitive_count_mesh",
    }
    if rest in simple:
        return rest
    if "." not in rest:
        return None
    stem, ty_s = rest.split(".", 1)
    ty = parse_num_ty(ty_s)
    if not ty:
        return None
    if stem in ("set_vertex_data_mesh", "set_primitive_data_mesh"):
        if ty[0] in ("f16", "f32", "i8", "i16", "i32") and 1 <= ty[1] <= 4:
            return stem
    elif stem == "set_indices_mesh":
        if ty[0] == "i8" and ty[1] in (2, 4):
            return stem
    elif stem in ("set_render_target_array_index_mesh", "set_viewport_array_index_mesh"):
        if ty[1] == 1 and ty[0] in ("i8", "i16", "i32"):
            return stem
    return None


def classify_intrinsic(name: str) -> IntrinsicClassification:
    """Classify one air.* intrinsic name against metal2vulkan-air + lowering + kits/AirNir."""
    air_nir_ok = name in AIR_NIR_INTRINSICS

    for prefix, feature, reason in UNDECODED_FEATURE_PREFIXES:
        if name.startswith(prefix):
            return IntrinsicClassification(
                name=name, air_family="UndecodedFeature",
                decode_status="undecoded_feature", coverage_status="unsupported",
                lower_category=f"unsupported_undecoded_feature:{feature}",
                condition_or_reason=reason, feature_gate=feature,
                air_nir_supported=air_nir_ok,
            )

    if name.startswith("air.intersect") or (
        name.startswith("air.") and name[4:].split(".")[0].endswith("_intersection_query")
    ):
        parsed_rt = _parse_intersect(name[4:]) if name.startswith("air.intersect") else None
        if parsed_rt is None:
            return IntrinsicClassification(
                name=name, air_family="Intersect",
                decode_status="undecoded_feature", coverage_status="unsupported",
                lower_category="unsupported_undecoded_feature:RayTracing",
                condition_or_reason="Undecoded ray tracing intrinsic -> Feature::RayTracing (NotImplemented)",
                feature_gate="RayTracing", air_nir_supported=air_nir_ok,
            )
        if parsed_rt["motion"]:
            return IntrinsicClassification(
                name=name, air_family="Intersect",
                decode_status="decoded", coverage_status="unsupported",
                lower_category="unsupported_not_representable",
                condition_or_reason="Motion ray tracing is NotRepresentable in Vulkan rayQuery (lower/raytracing/mod.rs:1242)",
                feature_gate="RayTracing", air_nir_supported=air_nir_ok,
            )
        if parsed_rt["curve"] or parsed_rt["fn_buf"]:
            feat = "IntersectionFunctionTable" if parsed_rt["fn_buf"] else "RayTracing"
            return IntrinsicClassification(
                name=name, air_family="Intersect",
                decode_status="decoded", coverage_status="unsupported",
                lower_category="unsupported_not_implemented",
                condition_or_reason=f"Curve data / intersection_function_buffer unimplemented -> Feature::{feat}",
                feature_gate=feat, air_nir_supported=air_nir_ok,
            )
        return IntrinsicClassification(
            name=name, air_family="Intersect",
            decode_status="decoded", coverage_status="supported",
            lower_category="supported_vk_feature_gated",
            condition_or_reason="Lowered via VK_KHR_ray_query + VK_KHR_acceleration_structure + bufferDeviceAddress (Kernel/graphics only if RT extensions enabled)",
            feature_gate="VkFeature(RayQuery+AccelerationStructure+BufferDeviceAddress)",
            air_nir_supported=air_nir_ok,
        )

    for prefix, reason in UNDECODED_UNKNOWN_PREFIXES:
        if name.startswith(prefix):
            return IntrinsicClassification(
                name=name, air_family="UnlistedUnknown",
                decode_status="unknown", coverage_status="unknown",
                lower_category="unknown_undecoded_listed",
                condition_or_reason=reason, feature_gate="UnknownIntrinsic",
                air_nir_supported=air_nir_ok,
            )

    if not name.startswith("air."):
        return IntrinsicClassification(
            name=name, air_family="NonAir", decode_status="unknown",
            coverage_status="unknown", lower_category="unknown_non_air",
            condition_or_reason="Not in air.* namespace", feature_gate="UnknownIntrinsic",
            air_nir_supported=air_nir_ok,
        )

    rest = name[4:]

    # 1. Convert
    if rest.startswith("convert."):
        parts = rest[8:].split(".")
        if len(parts) == 4:
            dk, dt, sk, st = parts
            if dk in ("f", "s", "u") and sk in ("f", "s", "u"):
                dty = parse_num_ty(dt)
                fp8 = parse_fp8(st)
                sty = ("i8", fp8[0]) if (fp8 and sk == "f") else parse_num_ty(st)
                if dty and sty and not (fp8 and sk != "f"):
                    dst_ok = ((dk == "f" and dty[0] in FLOAT_ELEMS)
                              or (dk == "s" and dty[0] in INT_ELEMS)
                              or (dk == "u" and (dty[0] in INT_ELEMS or dty[0] == "i1")))
                    src_ok = (dty[0] != "i1") if fp8 else (
                        (sk == "f" and sty[0] in FLOAT_ELEMS)
                        or (sk == "s" and sty[0] in INT_ELEMS)
                        or (sk == "u" and (sty[0] in INT_ELEMS or sty[0] == "i1"))
                    )
                    if dst_ok and src_ok and dty[1] == sty[1]:
                        if dty[0] == "i1" and sk == "f" and sty[0] not in ("f32", "f16"):
                            return IntrinsicClassification(
                                name=name, air_family="Convert",
                                decode_status="decoded", coverage_status="unsupported",
                                lower_category="unsupported_not_implemented",
                                condition_or_reason="Float->bool conversion only measured/lowered for f32 and f16 (lower/arith/mod.rs:2646)",
                                feature_gate="Lowering(Arith)", air_nir_supported=air_nir_ok,
                            )
                        return IntrinsicClassification(
                            name=name, air_family="Convert",
                            decode_status="decoded", coverage_status="supported",
                            lower_category="supported_unconditional",
                            condition_or_reason="Decoded & lowered (i64 via wide words if !shaderInt64; saturating float->int)",
                            feature_gate=None, air_nir_supported=air_nir_ok,
                        )

    # 2. Pack / Unpack
    for dir_tok in ("pack.", "unpack."):
        if rest.startswith(dir_tok):
            sub = rest[len(dir_tok):]
            if "." in sub:
                fmt, ty_s = sub.rsplit(".", 1)
                ty = parse_num_ty(ty_s)
                if fmt in PACK_FORMATS and ty and ty[0] in ("f16", "f32") and ty[1] == PACK_FORMATS[fmt][0]:
                    if dir_tok == "pack." and fmt in ("unorm.rg11b10f", "unorm.rgb9e5"):
                        return IntrinsicClassification(
                            name=name, air_family="Pack",
                            decode_status="decoded", coverage_status="unsupported",
                            lower_category="unsupported_not_implemented",
                            condition_or_reason="Packing to rg11b10f/rgb9e5 is not lowered (lower/arith/mod.rs:2579)",
                            feature_gate="Lowering(Arith)", air_nir_supported=air_nir_ok,
                        )
                    return IntrinsicClassification(
                        name=name, air_family="Pack",
                        decode_status="decoded", coverage_status="supported",
                        lower_category="supported_unconditional",
                        condition_or_reason="Decoded & lowered via GLSL.std.450 or exact arithmetic + sRGB table",
                        feature_gate=None, air_nir_supported=air_nir_ok,
                    )

    # 3. Sync
    if rest in ("wg.barrier", "simdgroup.barrier", "atomic.fence"):
        if rest == "wg.barrier":
            return IntrinsicClassification(
                name=name, air_family="Sync",
                decode_status="decoded", coverage_status="supported",
                lower_category="supported_stage_gated",
                condition_or_reason="Supported in workgroup stages (Kernel/Mesh/Object); refused in Fragment/Vertex (TileShading)",
                feature_gate="Stage(Workgroup) / TileShading", air_nir_supported=air_nir_ok,
            )
        return IntrinsicClassification(
            name=name, air_family="Sync",
            decode_status="decoded", coverage_status="supported",
            lower_category="supported_unconditional",
            condition_or_reason="Supported (simdgroup barrier / atomic fence; Device scope notes VulkanMemoryModelDeviceScope)",
            feature_gate=None, air_nir_supported=air_nir_ok,
        )

    # 4. Atomic
    if rest.startswith("atomic."):
        sub = rest[7:]
        if "." in sub:
            space, arest = sub.split(".", 1)
            if space in ("global", "local", "private"):
                op_found = None
                for op_tok in ("add", "sub", "min", "max", "and", "or", "xor", "xchg", "load", "store", "cmpxchg.weak"):
                    if arest.startswith(op_tok + "."):
                        op_found = op_tok
                        arest = arest[len(op_tok) + 1:]
                        break
                if op_found:
                    if "." in arest:
                        sign, ty_s = arest.split(".", 1)
                    else:
                        sign, ty_s = None, arest
                    ty = parse_num_ty(ty_s)
                    if ty and ty[1] == 1 and (sign in (None, "s", "u")):
                        el = ty[0]
                        priv = (space == "private")
                        scalar_ok = (
                            el == "i32"
                            or (el == "i64" and not priv)
                            or (el == "f32" and sign is None and (
                                op_found in ("add", "sub", "xchg", "load", "store")
                                or (op_found in ("min", "max") and not priv)
                            ))
                        )
                        int_mm = (el in INT_ELEMS) and (op_found in ("min", "max"))
                        bad_sign = sign is not None and op_found in ("xchg", "cmpxchg.weak")
                        if scalar_ok and not (int_mm and sign is None) and not bad_sign:
                            if space == "local" and el == "i64":
                                return IntrinsicClassification(
                                    name=name, air_family="Atomic",
                                    decode_status="decoded", coverage_status="unsupported",
                                    lower_category="unsupported_not_implemented",
                                    condition_or_reason="64-bit threadgroup atomics are not implemented (lower/access/atomic.rs:627)",
                                    feature_gate="Lowering(Access)", air_nir_supported=air_nir_ok,
                                )
                            if el == "i64":
                                return IntrinsicClassification(
                                    name=name, air_family="Atomic",
                                    decode_status="decoded", coverage_status="supported",
                                    lower_category="supported_vk_feature_gated",
                                    condition_or_reason="Requires BufferDeviceAddress + ShaderInt64 + ShaderBufferInt64Atomics",
                                    feature_gate="VkFeature(Int64Atomics+BufferDeviceAddress+ShaderInt64)",
                                    air_nir_supported=air_nir_ok,
                                )
                            return IntrinsicClassification(
                                name=name, air_family="Atomic",
                                decode_status="decoded", coverage_status="supported",
                                lower_category="supported_unconditional",
                                condition_or_reason=f"Decoded & lowered on {space} memory (i32 native / f32 via CAS or OpAtomicFAddEXT)",
                                feature_gate=None, air_nir_supported=air_nir_ok,
                            )

    # 5. Imageblock
    if rest in ("imageblock_data", "get_imageblock_width", "get_imageblock_height"):
        return IntrinsicClassification(
            name=name, air_family="Imageblock",
            decode_status="decoded", coverage_status="supported",
            lower_category="supported_stage_gated",
            condition_or_reason="Kernel explicit imageblock / Tile pipeline only; refused in Vertex/Fragment (Feature::Imageblocks)",
            feature_gate="Stage(Kernel/Tile)", air_nir_supported=air_nir_ok,
        )
    if rest.startswith("load.implicit_imageblock.") or rest.startswith("store.implicit_imageblock."):
        ty = parse_num_ty(rest.split(".implicit_imageblock.", 1)[1])
        if ty and ty[0] in ("f16", "f32", "i16", "i32") and 1 <= ty[1] <= 4:
            return IntrinsicClassification(
                name=name, air_family="Imageblock",
                decode_status="decoded", coverage_status="supported",
                lower_category="supported_frontend_or_tile_gated",
                condition_or_reason="Supported in metal2vulkan TileRenderPipeline (access::tile) only; refused as standalone Compute (Imageblocks) or Fragment (TileShading), and tile shaders are disabled in AdrenoMetal frontend",
                feature_gate="TileRenderPipeline / AdrenoMetal(supportsTileShaders=NO)",
                air_nir_supported=air_nir_ok,
            )

    # 6. Coherent
    if rest.startswith(("load.device_coherent.", "load.system_coherent.",
                        "store.device_coherent.", "store.system_coherent.")):
        c_rest = rest.split(".", 2)[2]
        if c_rest.startswith("volatile."):
            c_rest = c_rest[len("volatile."):]
        if "." in c_rest:
            ty_s, ptr_tok = c_rest.split(".", 1)
            ty = parse_num_ty(ty_s)
            ptr = _parse_addrspace_ptr(ptr_tok)
            if ty and ptr:
                if ptr[0] not in (1, 2):
                    return IntrinsicClassification(
                        name=name, air_family="Coherent",
                        decode_status="decoded", coverage_status="unsupported",
                        lower_category="unsupported_not_implemented",
                        condition_or_reason="Coherent access only lowered on Device/Constant address spaces (lower/access/mod.rs:2121)",
                        feature_gate="Lowering(Access)", air_nir_supported=air_nir_ok,
                    )
                return IntrinsicClassification(
                    name=name, air_family="Coherent",
                    decode_status="decoded", coverage_status="supported",
                    lower_category="supported_unconditional",
                    condition_or_reason="Decoded & lowered on Device/Constant memory (VulkanMemoryModel or Coherent storage)",
                    feature_gate=None, air_nir_supported=air_nir_ok,
                )

    # 7. Texture
    head, tail = (rest.split(".", 1) + [None])[:2]
    for stem, op_kind, tex_dims, depth_dims in TEX_OPS:
        if head.startswith(stem):
            after = head[len(stem):]
            depth, dim_tok = None, None
            if after.startswith("_texture_") and after[len("_texture_"):] in tex_dims:
                depth, dim_tok = False, after[len("_texture_"):]
            elif after.startswith("_depth_") and after[len("_depth_"):] in depth_dims:
                depth, dim_tok = True, after[len("_depth_"):]
            if dim_tok is not None:
                toks = tail.split(".") if tail else []
                coord16 = len(toks) > 1 and toks[0] == "i16"
                if coord16:
                    toks = toks[1:]
                texel = None
                if len(toks) == 1:
                    nt = parse_num_ty(toks[0])
                    if nt:
                        texel = (nt, None)
                elif len(toks) == 2 and toks[0] in ("s", "u"):
                    nt = parse_num_ty(toks[1])
                    if nt:
                        texel = (nt, toks[0])
                elif len(toks) > 2:
                    texel = False  # invalid
                if texel is not False and (len(toks) == 0 or texel is not None):
                    if op_kind == "CalculateLod":
                        el = texel[0][0] if texel else None
                        if depth or "ms" in dim_tok or dim_tok in ("1d", "cube_array") or el in ("i16", "i32"):
                            return IntrinsicClassification(
                                name=name, air_family="Texture",
                                decode_status="decoded", coverage_status="supported",
                                lower_category="supported_stage_gated",
                                condition_or_reason="Implicit LOD query supported in Fragment only (ImplicitLodOutsideFragment otherwise)",
                                feature_gate="Stage(Fragment)", air_nir_supported=air_nir_ok,
                            )
                        return IntrinsicClassification(
                            name=name, air_family="Texture",
                            decode_status="decoded", coverage_status="supported",
                            lower_category="supported_stage_gated",
                            condition_or_reason="LOD query supported in Fragment, Vertex, and Kernel (float color 2D/2D_array/3D/cube)",
                            feature_gate="Stage(Fragment/Vertex/Kernel)", air_nir_supported=air_nir_ok,
                        )
                    if op_kind == "WriteImageblockSlice":
                        return IntrinsicClassification(
                            name=name, air_family="Texture",
                            decode_status="decoded", coverage_status="supported",
                            lower_category="supported_stage_gated",
                            condition_or_reason="Requires Kernel/Tile explicit imageblock with literal origin=0, tail=false (Feature::Imageblocks otherwise)",
                            feature_gate="Stage(Kernel/Tile)", air_nir_supported=air_nir_ok,
                        )
                    if op_kind == "UlongAtomic" or (texel and texel[0][0] == "i64"):
                        return IntrinsicClassification(
                            name=name, air_family="Texture",
                            decode_status="decoded", coverage_status="supported",
                            lower_category="supported_vk_feature_gated",
                            condition_or_reason="ulong texture read/write/atomic; ulong atomics require ShaderImageInt64Atomics + ShaderInt64 + R64_UINT",
                            feature_gate="VkFeature(ShaderImageInt64Atomics)" if op_kind == "UlongAtomic" else None,
                            air_nir_supported=air_nir_ok,
                        )
                    return IntrinsicClassification(
                        name=name, air_family="Texture",
                        decode_status="decoded", coverage_status="supported",
                        lower_category="supported_unconditional",
                        condition_or_reason=f"Decoded & lowered ({op_kind} on {'depth' if depth else 'texture'}_{dim_tok})",
                        feature_gate=None, air_nir_supported=air_nir_ok,
                    )

    # 8. SamplerOp
    if rest == "get_read_sampler":
        return IntrinsicClassification(
            name=name, air_family="Sampler",
            decode_status="decoded", coverage_status="supported",
            lower_category="supported_unconditional",
            condition_or_reason="Decoded & lowered as intrinsic read sampler handle",
            feature_gate=None, air_nir_supported=air_nir_ok,
        )

    # 9. Derivative
    fast_d = rest.startswith("fast_")
    r_d = rest[5:] if fast_d else rest
    if "." in r_d:
        st_d, ty_d = r_d.split(".", 1)
        if st_d in ("dfdx", "dfdy") or (st_d == "fwidth" and not fast_d):
            ty = parse_num_ty(ty_d)
            if ty and ty[0] in ("f16", "f32"):
                return IntrinsicClassification(
                    name=name, air_family="Derivative",
                    decode_status="decoded", coverage_status="supported",
                    lower_category="supported_stage_gated",
                    condition_or_reason="Supported in Fragment (Fine) and Kernel (requires computeDerivativeGroupLinear + local size % 4 == 0); refused in Vertex",
                    feature_gate="Stage(Fragment/Kernel)", air_nir_supported=air_nir_ok,
                )

    # 10. BoolReduce
    if rest.startswith(("all.", "any.")):
        ty = parse_num_ty(rest.split(".", 1)[1])
        if ty and ty[0] == "i1" and ty[1] > 1:
            return IntrinsicClassification(
                name=name, air_family="BoolReduce",
                decode_status="decoded", coverage_status="supported",
                lower_category="supported_unconditional",
                condition_or_reason="Decoded & lowered via OpAll / OpAny",
                feature_gate=None, air_nir_supported=air_nir_ok,
            )

    # 11. Group (simd_ / quad_)
    if rest.startswith(("simd_", "quad_")):
        scope = "simd" if rest.startswith("simd_") else "quad"
        toks = rest[5:].split(".")
        stem_g = toks[0]
        if stem_g in GROUP_STEMS:
            shape_g, val_g, scopes = GROUP_STEMS[stem_g]
            if scope in scopes:
                ty = None
                valid_g = False
                if val_g == "None":
                    if (scope == "simd" and stem_g in ("ballot", "active_threads_mask") and len(toks) == 2 and parse_num_ty(toks[1]) == ("i64", 1)):
                        ty = ("i64", 1)
                        valid_g = True
                    elif not (scope == "simd" and stem_g in ("ballot", "active_threads_mask")) and len(toks) == 1:
                        valid_g = True
                elif len(toks) == 2:
                    ty = parse_num_ty(toks[1])
                    if ty and ty[0] in FLOAT_ELEMS and ty[0] != "bf16" and val_g == "Any":
                        valid_g = True
                elif len(toks) == 3 and toks[1] in ("s", "u"):
                    ty = parse_num_ty(toks[2])
                    if ty and ty[0] in INT_ELEMS:
                        valid_g = True
                if valid_g:
                    if ty and ty[0] == "i64" and stem_g not in ("ballot", "active_threads_mask"):
                        return IntrinsicClassification(
                            name=name, air_family="Group",
                            decode_status="decoded", coverage_status="unsupported",
                            lower_category="unsupported_invalid_input",
                            condition_or_reason="Metal forbids moving/combining 64-bit ints across lanes (lower/simd/mod.rs:968)",
                            feature_gate="SignatureMismatch", air_nir_supported=air_nir_ok,
                        )
                    return IntrinsicClassification(
                        name=name, air_family="Group",
                        decode_status="decoded", coverage_status="supported",
                        lower_category="supported_vk_feature_gated",
                        condition_or_reason="Lowered across subgroup/emulated tiers (Kernel/Compute emulatable via workgroup memory; Fragment cross-lane ops require Vulkan subgroup & shaderQuadControl)",
                        feature_gate="SubgroupOps / ShaderQuadControl(Fragment)", air_nir_supported=air_nir_ok,
                    )

    # 12. IsUniform
    if rest.startswith("is_uniform."):
        ty = parse_num_ty(rest[len("is_uniform."):])
        if ty:
            return IntrinsicClassification(
                name=name, air_family="IsUniform",
                decode_status="decoded", coverage_status="supported",
                lower_category="supported_canon_gated",
                condition_or_reason="Supported as asserted true when consumed solely by dropped llvm.assume; refused if observed at runtime (lower/simd/mod.rs:879)",
                feature_gate="UnobservedAssumption", air_nir_supported=air_nir_ok,
            )

    # 13. SimdgroupSize
    if rest in ("get_simdgroup_size.i16", "get_simdgroup_size.i32"):
        return IntrinsicClassification(
            name=name, air_family="SimdgroupSize",
            decode_status="decoded", coverage_status="supported",
            lower_category="supported_unconditional",
            condition_or_reason="Lowered to constant 32",
            feature_gate=None, air_nir_supported=air_nir_ok,
        )

    # 14. GlobalBuiltin
    if "." in rest:
        gstem, gty = rest.split(".", 1)
        if gstem in GLOBAL_BUILTIN_VARS and gty in ("i16", "i32"):
            if gstem == "get_thread_index_in_quadgroup":
                return IntrinsicClassification(
                    name=name, air_family="GlobalBuiltin",
                    decode_status="decoded", coverage_status="supported",
                    lower_category="supported_stage_gated",
                    condition_or_reason="Supported in Kernel/Mesh/Object at constant lane index; refused in Fragment (GlobalBuiltinInFragment)",
                    feature_gate="Stage(NonFragment)", air_nir_supported=air_nir_ok,
                )
            return IntrinsicClassification(
                name=name, air_family="GlobalBuiltin",
                decode_status="decoded", coverage_status="supported",
                lower_category="supported_canon_gated",
                condition_or_reason="Lowered by canon::global_builtin when lane index is constant; dynamic index refused (Dispatch)",
                feature_gate="ConstantLaneIndex", air_nir_supported=air_nir_ok,
            )

    # 15. SimdMatrix
    parsed_mat = _parse_simd_matrix(rest)
    if parsed_mat:
        if parsed_mat[0] == "16x16x16":
            return IntrinsicClassification(
                name=name, air_family="SimdMatrix",
                decode_status="decoded", coverage_status="unsupported",
                lower_category="unsupported_not_implemented",
                condition_or_reason="16x16x16 simdgroup matrix products are not implemented (lower/simd/matrix.rs:302)",
                feature_gate="SimdgroupMatrix", air_nir_supported=air_nir_ok,
            )
        return IntrinsicClassification(
            name=name, air_family="SimdMatrix",
            decode_status="decoded", coverage_status="supported",
            lower_category="supported_stage_gated",
            condition_or_reason="8x8 simdgroup matrix lowered in Kernel stage only (legacy non-const transpose & non-Kernel refused)",
            feature_gate="Stage(Kernel)", air_nir_supported=air_nir_ok,
        )

    # 16. FunctionConstant
    if rest == "is_function_constant_defined" or (
        rest.startswith("normalize_function_constant_predicate.")
        and rest[len("normalize_function_constant_predicate."):] in ("i8", "i16", "i32")
    ):
        return IntrinsicClassification(
            name=name, air_family="FunctionConstant",
            decode_status="decoded", coverage_status="supported",
            lower_category="supported_unconditional",
            condition_or_reason="Resolved cleanly by canonicalization when function constants are supplied (or zero-rest fallback)",
            feature_gate=None, air_nir_supported=air_nir_ok,
        )

    # 17. Fragment
    if rest in (
        "discard_fragment",
        "map_screen_to_physical_coordinates.v2f32.p2i8.i32",
        "map_physical_to_screen_coordinates.v2f32.p2i8.i32",
        "map_screen_to_physical_coordinates.v2i32.p2i8.i32",
        "map_physical_to_screen_coordinates.v2i32.p2i8.i32",
        "get_num_samples.i32",
        "quad_is_helper_thread",
        "simd_is_helper_thread",
    ):
        if rest in ("map_screen_to_physical_coordinates.v2i32.p2i8.i32",
                    "map_physical_to_screen_coordinates.v2i32.p2i8.i32"):
            return IntrinsicClassification(
                name=name, air_family="Fragment",
                decode_status="decoded", coverage_status="unsupported",
                lower_category="unsupported_not_implemented",
                condition_or_reason="Integer (uint2) rasterization-rate-map coordinate mapping is not implemented (lower/fragment/mod.rs:950)",
                feature_gate="RasterizationRateMap", air_nir_supported=air_nir_ok,
            )
        if rest in ("discard_fragment", "get_num_samples.i32"):
            return IntrinsicClassification(
                name=name, air_family="Fragment",
                decode_status="decoded", coverage_status="supported",
                lower_category="supported_stage_gated",
                condition_or_reason="Supported in Fragment stage only (get_num_samples operand must be 0)",
                feature_gate="Stage(Fragment)", air_nir_supported=air_nir_ok,
            )
        return IntrinsicClassification(
            name=name, air_family="Fragment",
            decode_status="decoded", coverage_status="supported",
            lower_category="supported_unconditional",
            condition_or_reason="Decoded & lowered (v2f32 rate maps expanded in canon::rate_map; is_helper_thread in all stages)",
            feature_gate=None, air_nir_supported=air_nir_ok,
        )

    # 18. AsyncCopy
    if rest in ("get_null_simdgroup_event", "is_null_simdgroup_event", "wait_simdgroup_events"):
        return IntrinsicClassification(
            name=name, air_family="AsyncCopy",
            decode_status="decoded", coverage_status="supported",
            lower_category="supported_canon_gated",
            condition_or_reason="Expanded by canon::async_copy in Kernel stage if event does not escape to memory/PHI/select",
            feature_gate="Stage(Kernel)+NoEscapingEvent", air_nir_supported=air_nir_ok,
        )
    if rest.startswith("simdgroup_async_copy_2d.") and rest.count(".") == 2:
        _, p_dst, p_src = rest.split(".", 2)
        d, s = _parse_addrspace_ptr(p_dst), _parse_addrspace_ptr(p_src)
        if d and s and d[1] == "i8" and s[1] == "i8" and {(d[0], s[0])} <= {(3, 1), (1, 3)}:
            if (d[0], s[0]) != (3, 1):
                return IntrinsicClassification(
                    name=name, air_family="AsyncCopy",
                    decode_status="decoded", coverage_status="unsupported",
                    lower_category="unsupported_not_implemented",
                    condition_or_reason="Only Threadgroup<-Device async copy is expanded by canon::async_copy (canon/async_copy.rs:98)",
                    feature_gate="Lowering(Access)", air_nir_supported=air_nir_ok,
                )
            return IntrinsicClassification(
                name=name, air_family="AsyncCopy",
                decode_status="decoded", coverage_status="supported",
                lower_category="supported_canon_gated",
                condition_or_reason="Expanded by canon::async_copy in Kernel with literal size in {1,2,4}, literal align, clamp==0",
                feature_gate="Stage(Kernel)+LiteralCopyParams", air_nir_supported=air_nir_ok,
            )

    # 19. FunctionTable
    if rest in (
        "get_function_pointer_visible_function_table",
        "get_size_visible_function_table",
        "is_null_visible_function_table",
        "get_null_intersection_function_table",
        "set_buffer_intersection_function_table.p1i8",
    ):
        if rest == "set_buffer_intersection_function_table.p1i8":
            return IntrinsicClassification(
                name=name, air_family="FunctionTable",
                decode_status="decoded", coverage_status="unsupported",
                lower_category="unsupported_not_implemented",
                condition_or_reason="Mutable intersection function table buffer setter refused (lower/select.rs:858)",
                feature_gate="IntersectionFunctionTable", air_nir_supported=air_nir_ok,
            )
        if rest == "get_null_intersection_function_table":
            return IntrinsicClassification(
                name=name, air_family="FunctionTable",
                decode_status="decoded", coverage_status="supported",
                lower_category="supported_vk_feature_gated",
                condition_or_reason="Lowered when consumed solely by raytracing::intersect (requires VK_KHR_ray_query)",
                feature_gate="VkFeature(RayQuery)", air_nir_supported=air_nir_ok,
            )
        return IntrinsicClassification(
            name=name, air_family="FunctionTable",
            decode_status="decoded", coverage_status="supported",
            lower_category="supported_canon_gated",
            condition_or_reason="Lowered via canon::devirt / lower::access::function_table when all call targets are linked; surviving calls refused (DynamicCall)",
            feature_gate="MTLLinkedFunctions+Devirt", air_nir_supported=air_nir_ok,
        )

    # 20. AccelerationStructure
    if rest == "get_instance_count_instance_acceleration_structure":
        return IntrinsicClassification(
            name=name, air_family="AccelerationStructure",
            decode_status="decoded", coverage_status="supported",
            lower_category="supported_unconditional",
            condition_or_reason="Lowered via binder PushField::InstanceCount (no VK ray tracing extension required)",
            feature_gate=None, air_nir_supported=air_nir_ok,
        )
    if rest in (
        "get_primitive_acceleration_structure_instance_acceleration_structure",
        "get_data_pointer_instance_acceleration_structure",
    ):
        return IntrinsicClassification(
            name=name, air_family="AccelerationStructure",
            decode_status="decoded", coverage_status="unsupported",
            lower_category="unsupported_not_implemented",
            condition_or_reason="Instance descriptor/primitive structure pointer queries are refused (lower/select.rs:872)",
            feature_gate="RayTracing", air_nir_supported=air_nir_ok,
        )

    # 21. Tensor
    if rest in (
        "get_descriptor_size_tensor",
        "get_extent_private_tensor.i32",
        "init_strided_private_tensor.i32.global",
        "init_strided_private_tensor.i32.local",
        "slice_private_tensor_private_tensor.s.i32",
    ):
        return IntrinsicClassification(
            name=name, air_family="Tensor",
            decode_status="decoded", coverage_status="unsupported",
            lower_category="unsupported_not_implemented",
            condition_or_reason="Tensor descriptor intrinsics are refused (lower/select.rs:877)",
            feature_gate="Tensors", air_nir_supported=air_nir_ok,
        )

    # 22. IndirectCommand
    parsed_icb = _parse_indirect_command(rest)
    if parsed_icb:
        icb_kind, icb_state = parsed_icb
        if icb_state == "unsupported":
            return IntrinsicClassification(
                name=name, air_family="IndirectCommand",
                decode_status="decoded", coverage_status="unsupported",
                lower_category="unsupported_not_implemented",
                condition_or_reason="SetObjectThreadgroupMemoryLength not modeled in GPU ICB records (lower/access/encode.rs:527)",
                feature_gate="GpuEncodedIndirectCommands", air_nir_supported=air_nir_ok,
            )
        if icb_state == "unsupported_render_state":
            return IntrinsicClassification(
                name=name, air_family="IndirectCommand",
                decode_status="decoded", coverage_status="unsupported",
                lower_category="unsupported_not_implemented",
                condition_or_reason="Indirect render fixed-function state setters refused (lower/access/encode.rs:568)",
                feature_gate="IndirectRenderState", air_nir_supported=air_nir_ok,
            )
        return IntrinsicClassification(
            name=name, air_family="IndirectCommand",
            decode_status="decoded", coverage_status="supported",
            lower_category="supported_vk_feature_gated",
            condition_or_reason=f"ICB {icb_kind} lowered when command/pipeline handle comes from tracked object word; needs BufferDeviceAddress + ShaderInt64 (+ stage stores)",
            feature_gate="VkFeature(BufferDeviceAddress+ShaderInt64)", air_nir_supported=air_nir_ok,
        )

    # 23. Mesh
    if _parse_mesh(rest):
        return IntrinsicClassification(
            name=name, air_family="Mesh",
            decode_status="decoded", coverage_status="supported",
            lower_category="supported_unconditional",
            condition_or_reason="Object/Mesh intrinsic lowered via VK_EXT_mesh_shader or compute emulation (Object payload plans currently unimplemented at pipeline link)",
            feature_gate=None, air_nir_supported=air_nir_ok,
        )

    # 24. Math
    fast_m = rest.startswith("fast_")
    r_m = rest[5:] if fast_m else rest
    mtoks = r_m.split(".")
    m_stem, m_sign, m_ty_s = None, None, None
    if len(mtoks) == 2:
        m_stem, m_ty_s = mtoks
    elif len(mtoks) == 3 and mtoks[1] in ("s", "u"):
        m_stem, m_sign, m_ty_s = mtoks
    if m_stem and m_ty_s:
        ty = parse_num_ty(m_ty_s)
        if ty:
            float_ok = m_sign is None and ty[0] in FLOAT_ELEMS and m_stem in FLOAT_STEMS and not (m_stem == "dot" and ty[1] <= 1)
            signed_ok = (not fast_m) and m_sign is not None and ty[0] in INT_ELEMS and m_stem in SIGNED_INT_STEMS
            int_ok = (not fast_m) and m_sign is None and ty[0] in INT_ELEMS and m_stem in INT_STEMS
            if float_ok or signed_ok or int_ok:
                if m_stem == "bswap" and int(ty[0][1:]) % 16 != 0:
                    return IntrinsicClassification(
                        name=name, air_family="Math",
                        decode_status="decoded", coverage_status="unsupported",
                        lower_category="unsupported_not_implemented",
                        condition_or_reason="bswap requires bit width multiple of 16",
                        feature_gate="Lowering(Arith)", air_nir_supported=air_nir_ok,
                    )
                if m_stem in ("frexp", "ilogb") and ty[0] not in ("f16", "f32"):
                    return IntrinsicClassification(
                        name=name, air_family="Math",
                        decode_status="decoded", coverage_status="unsupported",
                        lower_category="unsupported_not_implemented",
                        condition_or_reason="frexp/ilogb expansion only covers f16 and f32 (canon/routine.rs:69)",
                        feature_gate="Lowering(Arith)", air_nir_supported=air_nir_ok,
                    )
                return IntrinsicClassification(
                    name=name, air_family="Math",
                    decode_status="decoded", coverage_status="supported",
                    lower_category="supported_unconditional",
                    condition_or_reason="Decoded & lowered (i64 uses wide 32-bit emulation when !shaderInt64; >4 lanes chunked)",
                    feature_gate=None, air_nir_supported=air_nir_ok,
                )

    return IntrinsicClassification(
        name=name, air_family="UnlistedUnknown",
        decode_status="unknown", coverage_status="unknown",
        lower_category="unknown_unlisted",
        condition_or_reason="Outside metal2vulkan-air closed grammar (DeclClass::Unknown; Feature::UnknownIntrinsic if reachable)",
        feature_gate="UnknownIntrinsic", air_nir_supported=air_nir_ok,
    )


def inspect_mtlb_container(path: Path) -> dict[str, Any]:
    """Read MTLB header, function stages, and per-function CNST counts cleanly."""
    data = path.read_bytes()
    if len(data) < 0x58 or data[:4] != b"MTLB":
        return {"format": "non_mtlb", "bytes": len(data)}
    hdr = struct.unpack_from("<4sHHHBBHHQQQQQQQQQ", data, 0)
    fl_off, _fl_sz, pm_off, pm_sz, _pr_off, _pr_sz, _bc_off, _bc_sz = hdr[9:]
    count = struct.unpack_from("<I", data, fl_off)[0]
    cur = fl_off + 4
    stage_counts: Counter[int] = Counter()
    cnst_funcs = 0
    for _ in range(count):
        rsz = struct.unpack_from("<I", data, cur)[0]
        p, end = cur + 4, cur + rsz
        typ, pub_off = None, None
        while p < end:
            tag = data[p:p + 4]
            p += 4
            if tag == b"ENDT":
                break
            n = struct.unpack_from("<H", data, p)[0]
            p += 2
            val = data[p:p + n]
            if tag == b"TYPE" and n >= 1:
                typ = val[0]
            elif tag == b"OFFT" and n >= 24:
                pub_off = struct.unpack_from("<Q", val, 0)[0]
            p += n
        cur = end
        if typ is not None:
            stage_counts[typ] += 1
        if pub_off is not None and pm_off + pub_off + 4 <= len(data) and pub_off < pm_sz:
            psz = struct.unpack_from("<I", data, pm_off + pub_off)[0]
            pub_rec = data[pm_off + pub_off + 4: pm_off + pub_off + psz]
            if b"CNST" in pub_rec:
                cnst_funcs += 1
    file_type_names = {0: "executable", 1: "ci_kernels", 2: "dynamic"}
    return {
        "format": "mtlb",
        "bytes": len(data),
        "platform": hdr[1],
        "mtlb_version": f"{hdr[2]}.{hdr[3]}",
        "file_type": hdr[4],
        "file_type_name": file_type_names.get(hdr[4], f"unknown_{hdr[4]}"),
        "os": hdr[5],
        "os_version": f"{hdr[6]}.{hdr[7]}",
        "function_count": count,
        "type_tags": {str(k): v for k, v in sorted(stage_counts.items())},
        "functions_with_cnst_tag": cnst_funcs,
    }


def is_ui_priority_lib(relpath: str) -> bool:
    """Return True if library belongs to backboardd/SpringBoard/UI lock-screen families."""
    return any(relpath.startswith(p) for p in UI_LOCKSCREEN_PREFIXES)


def evaluate_module_readiness(
    mod: dict[str, Any],
    classifications: dict[str, IntrinsicClassification],
) -> tuple[str, list[str]]:
    """Classify one decoded AIR module's translation/pipeline readiness under metal2vulkan."""
    stage = mod["stage_name"]
    reasons: list[str] = []

    if stage == "intersection":
        reasons.append("unsupported_stage:TYPE_6_intersection")
    for intr in mod["air_intrinsics"]:
        c = classifications[intr]
        if c.coverage_status == "unsupported":
            reasons.append(f"unsupported_intrinsic:{intr}")
        elif c.coverage_status == "unknown":
            reasons.append(f"unknown_intrinsic:{intr}")
        elif c.lower_category == "supported_frontend_or_tile_gated":
            reasons.append(f"tile_implicit_imageblock:{intr}")
        elif c.air_family == "Sync" and intr == "air.wg.barrier" and stage in ("vertex", "fragment"):
            reasons.append("wg_barrier_in_render_stage")
        elif c.air_family == "Derivative" and stage == "vertex":
            reasons.append("derivative_in_vertex_stage")
        elif c.air_family == "SimdMatrix" and stage != "kernel":
            reasons.append("simdgroup_matrix_non_kernel")
        elif c.air_family == "GlobalBuiltin" and intr.startswith("air.get_thread_index_in_quadgroup") and stage == "fragment":
            reasons.append("global_quadgroup_id_in_fragment")
        elif c.lower_category == "supported_vk_feature_gated":
            reasons.append(f"vk_feature_gated:{c.feature_gate}")

    if any(r.startswith("unsupported_") for r in reasons):
        return ("unsupported", reasons)
    if stage == "ci":
        if any(r.startswith("unknown_") for r in reasons):
            return ("ci_kernel_requires_stitching_dead_f64_present", reasons)
        return ("ci_kernel_requires_stitching", reasons)
    if stage == "visible":
        return ("visible_link_or_stitch_only", reasons)
    if stage == "library":
        return ("dynamic_library_export", reasons)
    if any(r.startswith("tile_implicit_imageblock:") for r in reasons):
        return ("tile_kernel_blocked_in_frontend", reasons)
    if any(r.startswith("vk_feature_gated:") for r in reasons):
        return ("supported_vk_feature_gated", reasons)
    if any(r.startswith("unknown_") for r in reasons):
        return ("has_unknown_intrinsic", reasons)
    return ("standalone_stage_intrinsics_supported", reasons)


def sha256_file(path: Path) -> str:
    """Compute hex SHA-256 of a file without modifying it."""
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def verify_optional_m2v_checkout(m2v_dir: Path | None) -> dict[str, Any]:
    """Optionally inspect a local metal2vulkan reference directory if provided."""
    if m2v_dir is None or not m2v_dir.exists():
        return {
            "bridge_source_present_in_workspace": False,
            "reference_dir_checked": None,
            "pinned_upstream_commit": PINNED_M2V_COMMIT,
        }
    return {
        "bridge_source_present_in_workspace": True,
        "reference_dir_checked": str(m2v_dir),
        "pinned_upstream_commit": PINNED_M2V_COMMIT,
        "cargo_toml_sha256": sha256_file(m2v_dir / "Cargo.toml") if (m2v_dir / "Cargo.toml").is_file() else None,
        "intrinsics_mod_exists": (m2v_dir / "crates/metal2vulkan-air/src/intrinsics/mod.rs").is_file(),
    }


def analyze(
    input_dir: Path,
    output_dir: Path,
    metallibs_dir: Path | None,
    m2v_dir: Path | None,
    pretty: bool,
) -> dict[str, Any]:
    """Run full read-only AIR coverage intersection and write JSON deliverables."""
    air_modules_path = input_dir / "air-modules.json"
    report_path = input_dir / "nuwa-metal-20h392-report.json"
    if not air_modules_path.is_file() or not report_path.is_file():
        raise FileNotFoundError(f"Expected air-modules.json and nuwa-metal-20h392-report.json under {input_dir}")

    modules: list[dict[str, Any]] = json.loads(air_modules_path.read_text(encoding="utf-8"))
    gpu_a_report: dict[str, Any] = json.loads(report_path.read_text(encoding="utf-8"))

    mtlb_dir = metallibs_dir if metallibs_dir is not None else (input_dir / "metallibs")
    has_metallibs = mtlb_dir.is_dir()

    # Aggregate per-intrinsic usage across corpus
    intr_modules: Counter[str] = Counter()
    intr_stages: dict[str, Counter[str]] = defaultdict(Counter)
    intr_libs: dict[str, Counter[str]] = defaultdict(Counter)
    intr_priority: dict[str, Counter[str]] = defaultdict(Counter)
    lib_modules: dict[str, list[dict[str, Any]]] = defaultdict(list)

    for m in modules:
        lib_file = m["file"]
        stage = m["stage_name"]
        lib_modules[lib_file].append(m)
        is_qc = lib_file == PRIORITY_EXACT_PATHS["quartzcore"]
        is_rb = lib_file == PRIORITY_EXACT_PATHS["renderbox"]
        is_ci = ("CoreImage" in lib_file or "PortraitFilters.cifilter" in lib_file)
        is_ui = is_ui_priority_lib(lib_file)

        for name in m["air_intrinsics"]:
            intr_modules[name] += 1
            intr_stages[name][stage] += 1
            intr_libs[name][lib_file] += 1
            if is_qc:
                intr_priority[name]["quartzcore"] += 1
            if is_rb:
                intr_priority[name]["renderbox"] += 1
            if is_ci:
                intr_priority[name]["coreimage_all"] += 1
            if is_ui:
                intr_priority[name]["ui_lockscreen_related"] += 1

    classifications = {name: classify_intrinsic(name) for name in intr_modules}

    # Build coverage matrix sorted deterministically by (-module_count, name)
    matrix_entries: list[dict[str, Any]] = []
    status_counts: Counter[str] = Counter()
    status_module_uses: Counter[str] = Counter()
    lower_cat_counts: Counter[str] = Counter()
    lower_cat_uses: Counter[str] = Counter()
    family_stats: dict[str, Counter[str]] = defaultdict(Counter)

    for name, mod_cnt in sorted(intr_modules.items(), key=lambda kv: (-kv[1], kv[0])):
        c = classifications[name]
        status_counts[c.coverage_status] += 1
        status_module_uses[c.coverage_status] += mod_cnt
        lower_cat_counts[c.lower_category] += 1
        lower_cat_uses[c.lower_category] += mod_cnt
        family_stats[c.air_family][c.coverage_status] += 1
        family_stats[c.air_family]["distinct"] += 1
        family_stats[c.air_family]["module_uses"] += mod_cnt

        matrix_entries.append({
            "name": name,
            "air_family": c.air_family,
            "decode_status": c.decode_status,
            "coverage_status": c.coverage_status,
            "lower_category": c.lower_category,
            "feature_gate": c.feature_gate,
            "condition_or_reason": c.condition_or_reason,
            "air_nir_supported": c.air_nir_supported,
            "module_count": mod_cnt,
            "priority_module_counts": {
                "quartzcore": intr_priority[name]["quartzcore"],
                "renderbox": intr_priority[name]["renderbox"],
                "coreimage_all": intr_priority[name]["coreimage_all"],
                "ui_lockscreen_related": intr_priority[name]["ui_lockscreen_related"],
            },
            "by_stage": dict(sorted(intr_stages[name].items())),
            "library_count": len(intr_libs[name]),
            "top_libraries": [
                {"file": lib, "module_count": cnt}
                for lib, cnt in intr_libs[name].most_common(10)
            ],
        })

    # Module-level readiness across all 16,903 modules
    corpus_readiness: Counter[str] = Counter()
    corpus_readiness_by_stage: dict[str, Counter[str]] = defaultdict(Counter)
    for m in modules:
        r_status, _ = evaluate_module_readiness(m, classifications)
        corpus_readiness[r_status] += 1
        corpus_readiness_by_stage[m["stage_name"]][r_status] += 1

    # Priority framework and library breakdown (inspect all 142 libraries from report + priority focus)
    priority_libs_report: list[dict[str, Any]] = []
    all_libs_summary: list[dict[str, Any]] = []
    for lib_meta in gpu_a_report["air_metallibs"]["libraries"]:
        rel = lib_meta["file"]
        mods_in_lib = lib_modules.get(rel, [])
        distinct_lib_intr = sorted({n for m in mods_in_lib for n in m["air_intrinsics"]})
        lib_intr_status: Counter[str] = Counter(
            classifications[n].coverage_status for n in distinct_lib_intr
        )
        lib_lower_cat: Counter[str] = Counter(
            classifications[n].lower_category for n in distinct_lib_intr
        )
        mod_readiness: Counter[str] = Counter()
        mod_details: list[dict[str, Any]] = []
        for m in mods_in_lib:
            r_status, r_reasons = evaluate_module_readiness(m, classifications)
            mod_readiness[r_status] += 1
            if is_ui_priority_lib(rel) and r_status != "standalone_stage_intrinsics_supported":
                mod_details.append({
                    "index": m["index"],
                    "name": m["name"],
                    "stage": m["stage_name"],
                    "readiness": r_status,
                    "reasons": r_reasons,
                })

        container_info = None
        if has_metallibs and (mtlb_dir / rel).is_file():
            container_info = inspect_mtlb_container(mtlb_dir / rel)

        entry = {
            "file": rel,
            "kind": lib_meta["kind"],
            "bytes": lib_meta["bytes"],
            "sha256": lib_meta["sha256"],
            "ui_lockscreen_priority": is_ui_priority_lib(rel),
            "module_count": len(mods_in_lib),
            "triples": lib_meta.get("triples", {}),
            "stages": lib_meta.get("stages", {}),
            "container": container_info,
            "distinct_intrinsics_count": len(distinct_lib_intr),
            "intrinsics_coverage_counts": dict(lib_intr_status),
            "intrinsics_lower_category_counts": dict(lib_lower_cat),
            "module_readiness_counts": dict(mod_readiness),
            "unsupported_or_unknown_intrinsics": [
                {
                    "name": n,
                    "coverage_status": classifications[n].coverage_status,
                    "lower_category": classifications[n].lower_category,
                    "reason": classifications[n].condition_or_reason,
                }
                for n in distinct_lib_intr
                if classifications[n].coverage_status != "supported"
            ],
        }
        all_libs_summary.append(entry)
        if is_ui_priority_lib(rel):
            entry_priority = dict(entry)
            if rel in PRIORITY_EXACT_PATHS.values() or "CoreImage" in rel:
                entry_priority["non_trivial_modules"] = mod_details[:100]
                entry_priority["non_trivial_modules_truncated"] = len(mod_details) > 100
                entry_priority["non_trivial_modules_total"] = len(mod_details)
            priority_libs_report.append(entry_priority)

    air_nir_supported_uses = sum(intr_modules[n] for n in AIR_NIR_INTRINSICS if n in intr_modules)
    air_nir_only_modules = sum(
        1 for m in modules
        if m["stage_name"] in ("vertex", "fragment")
        and m["triple"] == "air64-apple-ios17.7.0"
        and set(m["air_intrinsics"]).issubset(AIR_NIR_INTRINSICS)
    )
    air_nir_intrinsic_subset_modules = sum(
        1 for m in modules if set(m["air_intrinsics"]).issubset(AIR_NIR_INTRINSICS)
    )
    air_nir_nonempty_subset_modules = sum(
        1 for m in modules
        if m["air_intrinsics"] and set(m["air_intrinsics"]).issubset(AIR_NIR_INTRINSICS)
    )

    m2v_check = verify_optional_m2v_checkout(
        m2v_dir if m2v_dir is not None else (input_dir.parents[2] / "UniXNU/.cache/gpu-reference/metal2vulkan")
    )

    summary = {
        "status": "self-checked, offline",
        "target_corpus": gpu_a_report["target"],
        "inputs": {
            "air_modules_json": str(air_modules_path),
            "air_modules_sha256": sha256_file(air_modules_path),
            "report_json": str(report_path),
            "report_sha256": sha256_file(report_path),
            "metallibs_inspected": has_metallibs,
        },
        "bridge_and_reference": {
            **m2v_check,
            "uniXNU_bridge_patches_expected": EXPECTED_PATCH_COUNT,
            "note": (
                "metal2vulkan upstream crate source is not committed inside the workspace; "
                "analysis combines UniXNU/drivers/AdrenoMetal/{NativeBridgeMetalFrontend.mm,bridge/*,bridge/patches/*} "
                f"with pinned steelbrain/metal2vulkan@{PINNED_M2V_COMMIT}."
            ),
        },
        "corpus_totals": {
            "metallib_files": gpu_a_report["air_metallibs"]["metallib_files_total"],
            "by_kind": gpu_a_report["air_metallibs"]["by_kind"],
            "decoded_modules": len(modules),
            "distinct_air_intrinsics": len(matrix_entries),
            "total_intrinsic_module_occurrences": sum(intr_modules.values()),
            "triples": gpu_a_report["air_metallibs"]["triples"],
            "stages": gpu_a_report["air_metallibs"]["stages"],
        },
        "metal2vulkan_intrinsic_coverage": {
            "by_distinct_intrinsic": {
                "supported": status_counts["supported"],
                "unsupported": status_counts["unsupported"],
                "unknown": status_counts["unknown"],
                "supported_pct": round(100.0 * status_counts["supported"] / len(matrix_entries), 2),
            },
            "by_module_occurrences": {
                "supported": status_module_uses["supported"],
                "unsupported": status_module_uses["unsupported"],
                "unknown": status_module_uses["unknown"],
                "supported_pct": round(100.0 * status_module_uses["supported"] / sum(intr_modules.values()), 2),
            },
            "by_lower_category_distinct": dict(sorted(lower_cat_counts.items())),
            "by_lower_category_module_uses": dict(sorted(lower_cat_uses.items())),
            "by_air_family": {k: dict(v) for k, v in sorted(family_stats.items())},
        },
        "metal2vulkan_module_readiness": {
            "overall": dict(corpus_readiness),
            "by_stage": {st: dict(cnts) for st, cnts in sorted(corpus_readiness_by_stage.items())},
        },
        "priority_libraries_overview": [
            {
                "file": e["file"],
                "kind": e["kind"],
                "module_count": e["module_count"],
                "stages": e["stages"],
                "triples": e["triples"],
                "file_type_name": e["container"]["file_type_name"] if e.get("container") and e["container"].get("format") == "mtlb" else e["kind"],
                "mtlb_version": e["container"].get("mtlb_version") if e.get("container") else None,
                "functions_with_cnst_tag": e["container"].get("functions_with_cnst_tag") if e.get("container") else None,
                "distinct_intrinsics_count": e["distinct_intrinsics_count"],
                "intrinsics_coverage_counts": e["intrinsics_coverage_counts"],
                "intrinsics_lower_category_counts": e["intrinsics_lower_category_counts"],
                "module_readiness_counts": e["module_readiness_counts"],
                "unsupported_or_unknown_intrinsics": [u["name"] for u in e["unsupported_or_unknown_intrinsics"]],
            }
            for e in priority_libs_report
        ],
        "kits_air_nir_baseline": {
            "supported_air_intrinsics": sorted(AIR_NIR_INTRINSICS),
            "supported_intrinsics_in_corpus": len(AIR_NIR_INTRINSICS & set(intr_modules)),
            "supported_module_occurrences": air_nir_supported_uses,
            "modules_with_only_air_nir_intrinsics_ignoring_triple_and_stage": air_nir_intrinsic_subset_modules,
            "modules_with_nonempty_air_nir_intrinsics_only": air_nir_nonempty_subset_modules,
            "modules_passing_triple_and_intrinsic_gates": air_nir_only_modules,
            "reason_for_zero": "All 16,903 20H392 modules target iOS 14/15/16 triples (never air64-apple-ios17.7.0) and air.version < 2.6.0; additionally AirNir rejects globals, function constants, textures, samplers, multi-BB CFG, and >2 intrinsics.",
        },
        "top_unsupported_intrinsics": [
            e for e in matrix_entries if e["coverage_status"] == "unsupported"
        ],
        "unknown_intrinsics": [
            e for e in matrix_entries if e["coverage_status"] == "unknown"
        ],
        "top_gated_intrinsics": [
            e for e in matrix_entries
            if e["coverage_status"] == "supported" and e["lower_category"] != "supported_unconditional"
        ][:40],
        "step3_host_compilation": {
            "attempted": False,
            "feasible_without_device_in_current_env": False,
            "blockers": [
                "Local Windows/WSL environment lacks Rust 1.98 toolchain (cargo/rustc) and spirv-val for MetalVulkanProbe.rs, lacks LLVM 23.1.3 (only Ubuntu LLVM 14.0.0 installed) for build-air-nir-host.py / air_nir, and lacks Apple iOS SDK / Xcode.",
                "macOS VM (wh1stl3@192.168.194.129) has TCP port 22 reachable, but MACVM_PW is unset in this subagent environment and SSH key auth fails with Permission denied (publickey,password,keyboard-interactive).",
            ],
        },
    }

    output_dir.mkdir(parents=True, exist_ok=True)
    indent = 2 if pretty else None
    (output_dir / "coverage-summary.json").write_text(
        json.dumps(summary, indent=2) + "\n", encoding="utf-8"
    )
    (output_dir / "intrinsics-matrix.json").write_text(
        json.dumps({
            "total_intrinsics": len(matrix_entries),
            "intrinsics": matrix_entries,
        }, indent=indent) + "\n", encoding="utf-8"
    )
    (output_dir / "priority-frameworks.json").write_text(
        json.dumps({
            "priority_libraries": priority_libs_report,
            "all_libraries_summary": all_libs_summary,
        }, indent=2) + "\n", encoding="utf-8"
    )

    # Sanity invariants
    assert len(matrix_entries) == 1017, f"Expected 1017 intrinsics, got {len(matrix_entries)}"
    assert sum(status_counts.values()) == 1017
    assert sum(corpus_readiness.values()) == len(modules)
    return summary


def main() -> int:
    """CLI entry point."""
    script_root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--input-dir",
        type=Path,
        default=script_root / "out/nuwa-metal-20h392-20261214",
        help="Read-only GPU-A output directory containing air-modules.json & report JSON.",
    )
    parser.add_argument(
        "--output-dir",
        type=Path,
        default=script_root / "out/nuwa-air-coverage-20261214",
        help="Destination directory for coverage JSON artifacts.",
    )
    parser.add_argument(
        "--metallibs-dir",
        type=Path,
        default=None,
        help="Optional override path to extracted metallibs/ (defaults to <input-dir>/metallibs).",
    )
    parser.add_argument(
        "--metal2vulkan-dir",
        type=Path,
        default=None,
        help="Optional local metal2vulkan reference checkout for source/hash check.",
    )
    parser.add_argument(
        "--pretty",
        action="store_true",
        help="Pretty-print intrinsics-matrix.json (default compact JSON to save space).",
    )
    args = parser.parse_args()

    summary = analyze(
        input_dir=args.input_dir,
        output_dir=args.output_dir,
        metallibs_dir=args.metallibs_dir,
        m2v_dir=args.metal2vulkan_dir,
        pretty=args.pretty,
    )
    cov = summary["metal2vulkan_intrinsic_coverage"]["by_distinct_intrinsic"]
    uses = summary["metal2vulkan_intrinsic_coverage"]["by_module_occurrences"]
    print(
        f"PASS: analyzed {summary['corpus_totals']['decoded_modules']} modules / "
        f"{summary['corpus_totals']['distinct_air_intrinsics']} distinct air.* intrinsics "
        f"-> supported={cov['supported']} ({cov['supported_pct']}%), "
        f"unsupported={cov['unsupported']}, unknown={cov['unknown']}; "
        f"module-uses supported={uses['supported']} ({uses['supported_pct']}%)"
    )
    print(f"Outputs written to: {args.output_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
