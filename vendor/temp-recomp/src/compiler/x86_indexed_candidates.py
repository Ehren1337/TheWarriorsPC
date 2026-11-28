"""Discover indexed producers from the recompiler's SDK-rooted candidate graph."""

from collections import Counter

from compiler.gpu_bank_binding import (
    ECX, ESP, adjacent_tail, analyze_bank_binding, calls_to, edges, reachable, returns,
)
from compiler.gpu_leaf_effects import Refusal, require, summarize_leaf, visible
from compiler.x86_effect_frontier import (
    describe_effect_frontier, indexed_source_call_frontier, indexed_source_sites,
    summarize_nested_stack_writes,
)
from compiler.x86_indexed_prebind import recognize_indexed_prebind
from compiler.x86_indexed_packer_tail import recognize_indexed_packer_tail
from compiler.x86_stack_offsets import trace_stack_offsets
from compiler.x86_stream_lifetime import recognize_stream_lifetime


def _project_stack_writes(call_offset, bounds, slot, upper_limit=0):
    begin, end = bounds
    require(-65536 <= begin <= end <= upper_limit, 'invalid stack-only call effects')
    entry = call_offset - 4
    span = [entry + begin, entry + end]
    require(span[1] <= slot or span[0] >= slot + 4, 'callee stack writes overlap holder')
    return span


def _holder_disjoint_calls(producer, bodies, instructions, offsets, original_calls, slot):
    effects = {}
    for effect in producer.get('stack_only_calls', []):
        site = effect['site']
        if site not in original_calls:
            continue
        callee = effect['callee']
        require(site not in effects and callee == instructions[site]['target'] and
                callee in bodies and bodies[callee].get('indirect_calls') and
                effect['return_pop'] == returns(bodies[callee]),
                'stack-only call changes target or return')
        require(0 < effect['indirect_invocations'] <= 256 and
                len(effect['arguments']) == 4 and callee in effect['closure'] and
                effect['argument_prefix'] in instructions and effect['argument_prefix'] < site,
                'invalid stack-only call effects')
        span = _project_stack_writes(offsets[site], effect['stack_write_bounds'], slot)
        effects[site] = effect | {'producer_stack_write_bounds': span}
    return effects


def _holder_disjoint_x87_calls(bodies, instructions, offsets, sites, slot):
    summaries = {}
    effects = {}
    for site in sorted(sites):
        callee = instructions[site]['target']
        if callee not in summaries:
            body = bodies[callee]
            blocked = (body['opaque_sites'] or body['external_entries'] or
                       body.get('preserved_entries', []))
            try:
                summaries[callee] = summarize_leaf(body | {'blocked': blocked})
            except Refusal:
                summaries[callee] = None
        summary = summaries[callee]
        if summary is None:
            continue
        bounds = [summary['private_stack_write_min'], summary['private_stack_write_end']]
        effects[site] = {'site': site, 'callee': callee,
                         'required_x87_inputs': summary['x87_inputs'],
                         'stack_write_bounds': bounds,
                         'producer_stack_write_bounds': _project_stack_writes(offsets[site], bounds, slot)}
    return effects


def _describe_packer_return(packer, instructions, successors, offsets, preserved_entries):
    """Bound the producer's ordinary return accesses after the packer."""
    start = packer['at'] + packer['length']
    require(packer['name'] == 'call' and successors[packer['at']] == {start},
            'packer lacks ordinary continuation')
    tail = sorted(reachable(successors, start))
    require(tail and len(tail) <= 32 and not set(tail).intersection(preserved_entries),
            'unbounded or separately linked producer return')
    require(instructions[tail[-1]]['name'] == 'ret' and
            all(successors[at] == {next_at} for at, next_at in zip(tail, tail[1:])),
            'nonlinear producer return')
    accesses = []
    for at in tail:
        row = instructions[at]
        require(row['name'] in ('mov', 'pop', 'add', 'lea', 'ret') and
                row['address_width'] == row['stack_width'] == 32, 'unproved producer return instruction')
        for operand in row['operands']:
            if operand['kind'] != 'mem' or row['name'] == 'lea':
                continue
            if not (operand['read'] or operand['write']):
                continue
            require(operand['index'] == -1 and operand['scale'] == 0 and operand['bits'] == 32,
                    'nonfixed producer return access')
            if operand['segment'] == 'ss' and operand['base'] == ESP and not operand['write']:
                base, displacement = 'entry_esp', offsets[at] + operand['disp']
            else:
                require(operand['segment'] == 'fs' and operand['base'] == -1 and
                        operand['write'] and not operand['read'], 'unproved producer return observer')
                base, displacement = 'fs', operand['disp']
            accesses.append({'site': at, 'base': base, 'displacement': displacement,
                             'bytes': 4, 'write': bool(operand['write'])})
    return {'resume': start, 'return': tail[-1], 'entry_esp_displacement': offsets[start],
            'instruction_count': len(tail), 'accesses': accesses}


def prove_producer_frame(producer, bodies, binding):
    """Locate the holder argument on the ordinary entry's stack."""
    offsets = trace_stack_offsets(producer, bodies)
    instructions, successors = edges(producer)
    call = instructions[binding['packer_site']]
    loads = []
    for row in adjacent_tail(producer, call, 6):
        if row['name'] != 'mov' or row['visible'] != 2:
            continue
        dest, source = visible(row)
        if (dest['kind'] == 'reg' and dest['reg'] == ECX and dest['bits'] == 32 and
                source['kind'] == 'mem' and source['base'] == ESP and source['index'] < 0 and
                source['bits'] == 32 and source['segment'] == 'ss' and
                source['disp'] == binding['producer_frame_holder_offset']):
            loads.append((row['at'], source['disp']))
    require(len(loads) == 1, 'ambiguous holder stack load')
    load, displacement = loads[0]
    slot = offsets[load] + displacement
    require(slot == 4, 'packer holder is not the first ordinary argument slot')

    predecessors = {at: set() for at in instructions}
    for at, targets in successors.items():
        for target in targets:
            predecessors[target].add(at)
    direct_stores, other_stores, original_calls = 0, set(), set()
    for at in sorted(reachable(predecessors, load)):
        row = instructions[at]
        if row['name'] == 'call':
            original_calls.add(at)
        for operand in visible(row):
            if operand['kind'] != 'mem' or not operand['write']:
                continue
            if operand['base'] != ESP or operand['index'] >= 0 or operand['segment'] != 'ss':
                other_stores.add(at)
                continue
            require(row['name'] != 'pop' and operand['bits'] > 0,
                    'unknown direct producer stack store')
            start = offsets[at] + operand['disp']
            stop = start + (operand['bits'] + 7) // 8
            require(stop <= slot or start >= slot + 4, 'direct stack write overlaps holder slot')
            direct_stores += 1
    effects = _holder_disjoint_calls(producer, bodies, instructions, offsets, original_calls, slot)
    x87 = _holder_disjoint_x87_calls(bodies, instructions, offsets, original_calls - effects.keys(), slot)
    unproved = original_calls - effects.keys() - x87.keys()
    nested = {}
    for site in sorted(unproved):
        callee = instructions[site]['target']
        try:
            summary = summarize_nested_stack_writes(bodies, callee)
        except Refusal:
            continue
        nested[site] = summary | {'site': site, 'callee': callee,
                                  'producer_stack_write_bounds': _project_stack_writes(
                                      offsets[site], summary['stack_write_bounds'], slot,
                                      4 + summary['return_pop'])}
    frame = {'entry': producer['owner'], 'entry_slot': slot, 'load': load,
             'load_esp': offsets[load], 'call_esp': offsets[call['at']],
             'peak_frame': -min(offsets.values()), 'reachable_instructions': len(offsets),
             'fallthrough_splits': producer.get('fallthrough_splits', []),
             'preserved_entries': producer.get('preserved_entries', []),
             'disjoint_direct_stack_stores': direct_stores,
             'unproved_store_sites': sorted(other_stores),
             'unproved_call_sites': sorted(unproved - nested.keys())}
    if effects:
        frame['holder_disjoint_calls'] = list(effects.values())
    if x87:
        frame['holder_disjoint_x87_calls'] = list(x87.values())
    if nested:
        frame['holder_disjoint_nested_calls'] = list(nested.values())
    try:
        frame['packer_return'] = _describe_packer_return(
            call, instructions, successors, offsets, frame['preserved_entries'])
    except Refusal as problem:
        frame['packer_return_refusal'] = str(problem)
    return frame


def recognize_indexed_candidates(report):
    if report['schema'] != 1:
        raise ValueError('Unknown indexed analysis schema')
    result = {'status': 'unsupported_sdk_layout', 'candidates': [],
              'refusals': {}, 'runtime_enabled': False, 'packer_tails': [], 'packer_tail_refusals': []}
    if not report['complete']:
        return result | {'status': 'incomplete_decode'}
    stream = report['stream_bind']
    device, device_cell = report['device'], report['device_cell']
    if report['record_version'] != 3925 or not all((stream, device, device_cell)):
        return result

    bodies = report['bodies']
    by_owner = {body['owner']: body for body in bodies}
    if len(bodies) != len(by_owner):
        raise ValueError('Repeated indexed analysis body')
    result['status'] = 'no_supported_shape'
    calls = {owner: [row['target'] for row in body['instructions'] if row['name'] == 'call']
             for owner, body in by_owner.items()}
    if stream not in calls or any(target not in by_owner for target in calls[stream]):
        return result
    try:
        lifetime = recognize_stream_lifetime(bodies, stream)
    except Refusal as problem:
        return result | {'refusals': {str(problem): 1}}
    if lifetime['device'] != device_cell:
        return result | {'refusals': {'stream device cell differs from SDK binding': 1}}

    refusals = Counter()
    for outer, targets in calls.items():
        if len(targets) != 3 or len(set(targets)) != 3:
            continue
        acquire, producer, render = targets
        if calls.get(render, []).count(stream) != 1 or not calls.get(producer):
            continue
        direct = {outer, acquire, producer, render}
        if not direct <= by_owner.keys() or any(by_owner[owner]['opaque_sites'] for owner in direct - {producer}):
            refusals['opaque outer, acquire or renderer path'] += 1
            continue
        site = calls_to(by_owner[render], stream)[0]['at']
        try:
            prefix = recognize_indexed_prebind(bodies, render, site, device, device_cell)
        except (Refusal, KeyError) as problem:
            refusals[str(problem) if isinstance(problem, Refusal) else 'missing decoded SDK helper'] += 1
            continue
        for packer in sorted(set(calls[producer]) & by_owner.keys()):
            if by_owner[packer]['opaque_sites']:
                continue
            try:
                binding = analyze_bank_binding({'bodies': bodies, 'outer': outer,
                    'producer': producer, 'packer': packer, 'render': render, 'stream_bind': stream})
            except (Refusal, KeyError) as problem:
                refusals[str(problem) if isinstance(problem, Refusal) else 'missing decoded bank helper'] += 1
                continue
            body = by_owner[producer]
            candidate = {'producer': producer, 'renderer': render, 'packer': packer,
                         'bank': binding, 'stream': lifetime, 'prebind': prefix,
                         'producer_opaque_sites': body['opaque_sites'],
                         'producer_external_entries': body['external_entries']}
            try:
                frame = prove_producer_frame(body, by_owner, binding)
            except Refusal as problem:
                candidate['producer_frame_refusal'] = str(problem)
            else:
                candidate['ordinary_entry_frame'] = frame
                candidate['unresolved_call_effects'] = describe_effect_frontier(
                    body, by_owner, frame['unproved_call_sites'])
            result['candidates'].append(candidate)
    if result['candidates']:
        result['status'] = 'recognized_not_runtime_admitted'
        certified_calls = {(site, target) for site, target, _, certified in
                           indexed_source_sites(result, report) if certified}
        packer_entries = Counter(candidate['packer'] for candidate in result['candidates'])
        for candidate in result['candidates']:
            if 'ordinary_entry_frame' in candidate:
                candidate['source_call_frontier'] = indexed_source_call_frontier(
                    by_owner[candidate['producer']], certified_calls)
            try:
                require(packer_entries[candidate['packer']] == 1, 'ambiguous reduced packer owner')
                source_submission = (report.get('source_fence'), report.get('source_kick'),
                                     report.get('source_push_space'))
                tail = recognize_indexed_packer_tail(candidate, by_owner, source_submission)
            except (Refusal, KeyError) as problem:
                result['packer_tail_refusals'].append({
                    'entry': candidate['packer'],
                    'reason': 'incomplete packer evidence' if isinstance(problem, KeyError) else str(problem),
                })
            else:
                result['packer_tails'].append(tail)
    result['refusals'] = dict(sorted(refusals.items()))
    return result


def render_indexed_packer_bindings(report, xbe_hash, config_hash):
    """Emit data for inspecting calls. It does not enable a GPU replacement."""
    def fields(values, names):
        return ', '.join(f"{values[name]}u" for name in names.split())

    text = ['#pragma once', '#include "indexed_packer_binding.h"', '#include <array>',
            '#include <string_view>', '', 'namespace temp_recomp::generated_indexed_packers {',
            f'inline constexpr std::string_view ImageSha256 = "{xbe_hash}";',
            f'inline constexpr std::string_view ConfigSha256 = "{config_hash}";', '']
    recipes = []
    counts = Counter(c['bank']['packer_site'] for c in report['candidates'])
    for candidate in report['candidates']:
        bank = candidate['bank']
        frame = candidate.get('ordinary_entry_frame', {})
        inputs, tail = bank.get('packer_input'), frame.get('packer_return')
        if not inputs or not tail or counts[bank['packer_site']] != 1:
            continue
        name = f"ReturnAccesses{len(recipes)}"
        accesses = tail['accesses']
        text.append(f'inline constexpr std::array<IndexedPackerReturnAccess, {len(accesses)}> {name}{{{{')
        for access in accesses:
            base = {'entry_esp': 'EntryStack', 'fs': 'Fs'}[access['base']]
            text.append(f"    {{IndexedPackerBase::{base}, {access['displacement']}, {access['bytes']}u}},")
        text.append('}};')
        bank_init = fields(bank, 'owner_offset bank_offset record_offset record_stride data_pointer_offset '
                                'vertex_count_offset resource_data_offset canonical_alias_mask stride capacity')
        input_init = fields(inputs, 'object_register column_slot row_slot source_slot source_address '
                                    'source_row_stride source_record_stride')
        identity = (candidate['producer'], bank['packer_site'], candidate['packer'], tail['resume'], inputs['return_pop'])
        recipes.append(f"    {{{', '.join(f'{value}u' for value in identity)},\n"
                       f'     {{{bank_init}}},\n'
                       f"     {{{input_init}, {frame['call_esp']}, {frame['entry_slot']}u, {name}}}}},")
    text.extend([f'inline constexpr std::array<IndexedPackerBindingRecipe, {len(recipes)}> Recipes{{{{',
                 *recipes, '}};', '', '} // namespace temp_recomp::generated_indexed_packers', ''])
    return '\n'.join(text)
