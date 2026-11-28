"""Shared benchmark metadata. No game,graphics device or environment mutations."""

CORE_RENDERER_SETTINGS = frozenset({
    'TEMP_RECOMP_DYNAMIC_ROWS', 'TEMP_RECOMP_DYNAMIC_ROWS_CONTROL',
    'TEMP_RECOMP_DRAW_BINDING_REUSE', 'TEMP_RECOMP_SRV_SOURCES',
    'TEMP_RECOMP_SRV_REUSE', 'TEMP_RECOMP_SRV_HISTORY',
    'TEMP_RECOMP_PACKED_VERTEX_CONSTANTS', 'TEMP_RECOMP_COMPACT_CONSTANTS',
    'TEMP_RECOMP_DIRECT_TEXTURE_UPLOADS', 'TEMP_RECOMP_GPU_TIMING',
    'TEMP_RECOMP_SNAPSHOT_STORAGE_REUSE', 'TEMP_RECOMP_GEOMETRY_TRANSFER',
    'TEMP_RECOMP_QUEUED_GPU_WORK_MARKERS', 'TEMP_RECOMP_GPU_WAIT_SPIN_US',
    'TEMP_RECOMP_GPU_WAIT_PROBE_MS', 'TEMP_RECOMP_VISIBILITY_CLOSE_BEFORE_DRAIN',
    'TEMP_RECOMP_TRACE_GPU_QUEUE', 'TEMP_RECOMP_REENTRANT_COMPLETION_PRESENT',
    'TEMP_RECOMP_FORCE_PERF_TIMING', 'TEMP_RECOMP_SHADER_CACHE_DIR',
    'XBE_PERF', 'XBE_D3D12_DEBUG',
})


def record_renderer_settings(environment, extra_keys=()):
    """Record unset selectors explicitly;their defaults belong to the tested exe."""
    return {name:environment.get(name) for name in sorted(CORE_RENDERER_SETTINGS.union(extra_keys))}


def renderer_settings_key(settings, *, varied=()):
    """Reject incomplete/malformed evidence. Compare every other recorded setting.

    Callers must separately verify the varied selectors,executable identity and
    workload. Identical omitted selectors imply identical defaults only for the
    same binary. Unknown future keys remain significant; no guessed defaults.
    """
    if not isinstance(settings,dict) or not CORE_RENDERER_SETTINGS.union(varied) <= settings.keys():
        return None
    if any(not isinstance(k,str) or (v is not None and not isinstance(v,str)) for k,v in settings.items()):
        return None
    return tuple(sorted((k,v) for k,v in settings.items() if k not in varied))
