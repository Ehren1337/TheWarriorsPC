"""List unresolved effects on reachable decoded call paths.

Addresses are operand recipes, with no guest memory or aliasing assumption.
The report does not authorize skipping, reordering, or offloading a call.
"""

from collections import defaultdict, deque

from compiler.gpu_bank_binding import ESP, edges, reachable, returns
from compiler.gpu_leaf_effects import Refusal, require, visible
from compiler.x86_stack_offsets import trace_stack_offsets


def summarize_nested_stack_writes(bodies, target):
    """Bound writes to each frame and its callee-popped argument words."""
    remaining = 1024
    def visit(owner, path):
        nonlocal remaining
        require(owner in bodies and owner not in path and len(path) < 3,
                'unresolved or recursive stack write path')
        body = bodies[owner]
        rows = body['instructions']
        remaining -= len(rows)
        require(remaining >= 0, 'nested stack write instruction limit')
        offsets = trace_stack_offsets(body, bodies)
        pop = returns(body)
        require(0 <= pop <= 128 and pop % 4 == 0, 'unknown nested argument extent')
        begin, argument_end = 0, 0

        def account(start, end):
            nonlocal begin, argument_end
            if end <= 0:
                begin = min(begin, start)
            else:
                require(4 <= start and end <= 4 + pop, 'nested write reaches return or caller')
                argument_end = max(argument_end, end)

        nonstack_reads = False
        children = set()
        for row in rows:
            opcode = row['name']
            require(row.get('address_width') == 32 and row.get('stack_width') == 32,
                    'non-32-bit stack write path')
            sp = offsets[row['at']]
            if opcode == 'call':
                callee = row['target']
                child = visit(callee, path + (owner,))
                lower, upper = child['stack_write_bounds']
                account(sp - 4 + lower, sp - 4)
                if upper:
                    account(sp, sp - 4 + upper)
                nonstack_reads |= child['has_nonstack_reads']
                children.add(callee)
                children.update(child['callees'])
            if opcode == 'lea':
                continue
            for operand in row['operands']:
                if operand['kind'] != 'mem':
                    continue
                stack = _memory_effect(operand) == 'esp_relative'
                nonstack_reads |= bool(operand['read'] and not stack)
                if not operand['write']:
                    continue
                require(stack and opcode in ('push', 'call', 'mov', 'fstp', 'fst') and
                        0 < operand['bits'] <= 128 and operand['bits'] % 8 == 0,
                        'unproved nested memory write')
                start = sp - 4 if opcode in ('push', 'call') else sp + operand['disp']
                account(start, start + operand['bits'] // 8)
        return {'callees': sorted(children), 'stack_write_bounds': [begin, argument_end], 'return_pop': pop,
                'has_nonstack_reads': nonstack_reads}

    result = visit(target, ())
    require(result['callees'], 'expected nested calls')
    return result


def _memory_effect(operand):
    if operand['segment'] not in ('ds', 'ss', 'es'):
        return 'segmented'
    base, index = operand['base'], operand['index']
    if base == index == -1:
        return 'absolute'
    if base == 4 and index == -1 and operand['segment'] == 'ss':
        return 'esp_relative'
    return 'register_address'


def _call_effects(bodies, target):
    pending = deque([(target, 0)])
    visited = set()
    opaque, unresolved, opaque_entries, branch_exits = set(), set(), set(), set()
    absolute, other_writes = set(), set()
    instructions = 0
    while pending:
        owner, depth = pending.popleft()
        if owner in visited:
            continue
        body = bodies[owner]
        inside = {row['at'] for row in body['instructions']}
        visited.add(owner)
        opaque.update((owner, site) for site in body['opaque_sites'])
        opaque_entries.update((owner, site) for site in body['external_entries'])
        for row in body['instructions']:
            site = row['at']
            instructions += 1
            if row['name'] == 'call':
                callee = row['target']
                if callee not in bodies or (depth == 2 and callee not in visited):
                    unresolved.add((owner, site, callee))
                elif callee not in visited:
                    pending.append((callee, depth + 1))
            elif row['name'].startswith('j') and row['target'] not in inside:
                branch_exits.add((owner, site, row['target']))
            if row['name'] == 'lea':
                continue
            for operand in row['operands']:
                if operand['kind'] != 'mem':
                    continue
                mode = _memory_effect(operand)
                if mode == 'absolute':
                    absolute.add((owner, site, operand['disp'] & 0xffffffff,
                                  operand['bits'], operand['read'], operand['write']))
                elif operand['write'] and mode != 'esp_relative':
                    other_writes.add((owner, site, mode))
    return {'decoded_owners': sorted(visited), 'decoded_instructions': instructions,
            'opaque_sites': sorted(opaque), 'external_entries': sorted(opaque_entries),
            'unresolved_calls': sorted(edge for edge in unresolved if edge[2] not in visited),
            'branch_exits': sorted(branch_exits), 'absolute_accesses': sorted(absolute),
            'other_nonstack_write_sites': sorted(other_writes)}


def _access_origin(origin, displacement):
    if origin is None:
        return None
    reg, start = origin
    return reg, start + displacement


def _register_accesses(body, bodies, allow_link_dependencies):
    """Analyze a closed, forward-only function and optionally one level of calls."""
    rows = body['instructions']
    permitted = {'mov', 'lea', 'push', 'pop', 'ret', 'test', 'fnstsw', 'fld', 'fstp',
                 'fadd', 'faddp', 'fsub', 'fsubp', 'fmul', 'fcom', 'fcomp',
                 'jmp', 'jp', 'jnz'}
    splits = body.get('fallthrough_splits', [])
    if allow_link_dependencies:
        permitted |= {'call', 'add', 'sub', 'xor', 'fst', 'fabs', 'jnp', 'jz'}
    require(1 <= len(rows) <= 256 and (allow_link_dependencies or not body.get('preserved_entries')) and
            all(row['name'] in permitted and row.get('address_width') == 32 and
                row.get('stack_width') == 32 for row in rows), 'unsupported leaf operation')
    instructions, graph = edges(body)
    require(all(target > site for site, targets in graph.items() for target in targets),
            'cyclic or backward leaf edge')
    require(not any(row['name'] == 'call' and row['target'] == body['owner'] for row in rows),
            'recursive call footprint')
    offsets = trace_stack_offsets(body, bodies)
    dependencies = []
    for site, split in splits:
        separate = bodies[split]
        split_rows, split_edges = edges(separate)
        require(not separate['opaque_sites'] and not separate.get('preserved_entries') and
                all(instructions.get(at) == row and graph[at] == split_edges[at]
                    for at, row in split_rows.items()) and
                reachable(graph, split) == split_rows.keys(),
                'separate entry differs from producer fallthrough')
        dependencies.append((site, split, 'fallthrough'))
    entries = {body['owner']: [(reg, 0) for reg in range(8)]}
    writes, reads, absolute_reads = [], [], []
    complete_reads = True
    exits = []
    nested_instruction_budget = 512

    def record(site, origin, size, read, write):
        nonlocal complete_reads
        if origin is not None:
            reg, displacement = origin
            if reg >= 0:
                if write:
                    writes.append((site, reg, displacement, size))
                if read:
                    reads.append((site, reg, displacement, size))
                return
            if not write:
                address = displacement & 0xffffffff
                if address + size <= 1 << 32:
                    absolute_reads.append((site, address, size))
                    return
        require(not write, 'unknown write address')
        complete_reads = False

    for site, row in sorted(instructions.items()):
        opcode = row['name']
        operands = visible(row)
        if opcode in ('push', 'pop'):
            require(len(operands) == 1 and operands[0]['kind'] == 'reg', 'non-register push or pop')
        sources = entries[site]
        sources[ESP] = (ESP, offsets[site])
        registers = sources[:]
        for operand in row['operands']:
            if operand['kind'] == 'reg' and operand['reg'] >= 0 and operand['write']:
                registers[operand['reg']] = None
        memory = [op for op in row['operands'] if op['kind'] == 'mem']
        if opcode in ('push', 'pop', 'call', 'ret'):
            require(len(memory) == 1 and memory[0]['base'] == ESP and memory[0]['index'] == -1 and
                    memory[0]['disp'] == 0 and memory[0]['bits'] == 32 and memory[0]['segment'] == 'ss' and
                    bool(memory[0]['write']) == (opcode in ('push', 'call')) and
                    bool(memory[0]['read']) == (opcode in ('pop', 'ret')), 'unknown implicit stack access')
        for operand in memory:
            if opcode == 'lea' or not (operand['read'] or operand['write']):
                continue
            reg, bits = operand['base'], operand['bits']
            flat = (operand['index'] == -1 and operand['scale'] == 0 and
                    operand['segment'] in ('ds', 'ss') and 0 < bits <= 128 and bits % 8 == 0)
            origin = None
            if flat and -1 <= reg < len(sources):
                origin = (-1, 0) if reg == -1 else sources[reg]
                displacement = operand['disp'] - (4 if opcode in ('push', 'call') else 0)
                origin = _access_origin(origin, displacement)
            record(site, origin, bits // 8, operand['read'], operand['write'])
        if opcode == 'call':
            target = row['target']
            child = bodies[target]
            nested_instruction_budget -= len(child['instructions'])
            require(nested_instruction_budget >= 0, 'nested access instruction limit')
            effects, end_registers = _register_accesses(child, bodies, False)
            dependencies.append((site, target, 'call'))
            child_entry = sources[:]
            child_entry[ESP] = (ESP, offsets[site] - 4)
            for access in effects['writes']:
                at, reg, displacement, size = access
                record(at, _access_origin(child_entry[reg], displacement), size, False, True)
            complete_reads &= 'reads' in effects
            for at, reg, displacement, size in effects.get('reads', []):
                record(at, _access_origin(child_entry[reg], displacement), size, True, False)
            absolute_reads.extend(effects.get('absolute_reads', []))
            registers = [origin if origin is None or origin[0] < 0 else
                         _access_origin(child_entry[origin[0]], origin[1])
                         for origin in end_registers]
        if opcode in ('mov', 'lea') and len(operands) == 2:
            dest, source = operands
            if dest['kind'] == 'reg' and dest['reg'] >= 0 and dest['bits'] == 32:
                if opcode == 'mov' and source['kind'] == 'reg' and source['reg'] >= 0 and source['bits'] == 32:
                    registers[dest['reg']] = sources[source['reg']]
                elif opcode == 'mov' and source['kind'] == 'imm' and allow_link_dependencies:
                    registers[dest['reg']] = (-1, source['value'] & 0xffffffff)
                elif (opcode == 'lea' and source['kind'] == 'mem' and source['index'] == -1 and
                      source['scale'] == 0 and source['base'] >= 0 and sources[source['base']] is not None):
                    base, displacement = sources[source['base']]
                    registers[dest['reg']] = (base, displacement + source['disp'])
        for target in graph[site]:
            before = entries.get(target)
            entries[target] = registers[:] if before is None else [
                old if old == new else None for old, new in zip(before, registers)]
        if opcode == 'ret':
            exits.append(sources)
    result = {'writes': writes, 'requires_live_registers': sorted({reg for _, reg, _, _ in writes} - {ESP})}
    if complete_reads:
        result['reads'] = reads
        if absolute_reads:
            result['absolute_reads'] = absolute_reads
    if dependencies:
        result['original_link_dependencies'] = sorted(dependencies)
    return result, [value if all(other[index] == value for other in exits) else None
                    for index, value in enumerate(exits[0])]


def _register_write_footprint(body, bodies):
    """Bound entry-relative accesses without claiming linked dependency identity."""
    linked = bool(body.get('fallthrough_splits')) or any(row['name'] == 'call' for row in body['instructions'])
    return _register_accesses(body, bodies, linked)[0]


def describe_effect_frontier(producer, bodies, sites):
    """Group unproved producer calls by target and list their possible effects."""
    selected = set(sites)
    grouped = defaultdict(list)
    for row in producer['instructions']:
        if row['at'] in selected and row['name'] == 'call':
            grouped[row['target']].append(row['at'])
    results = []
    for target, call_sites in sorted(grouped.items()):
        result = {'target': target, 'producer_call_sites': call_sites, **_call_effects(bodies, target)}
        try:
            result['register_write_footprint'] = _register_write_footprint(bodies[target], bodies)
        except Refusal as error:
            result['access_footprint_refusal'] = str(error)
        results.append(result)
    return results


def _indexed_call_plans(report):
    def ranges(rows):
        result = tuple(dict.fromkeys((reg, displacement, size) for _, reg, displacement, size in rows))
        if any(not -(1 << 31) <= displacement < (1 << 31) for _, displacement, _ in result):
            return ()
        return result

    plans = defaultdict(set)
    for candidate in report['candidates']:
        for target in candidate.get('unresolved_call_effects', []):
            footprint = target.get('register_write_footprint')
            if footprint is None or footprint.get('original_link_dependencies'):
                continue
            writes = ranges(footprint['writes'])
            reads = ranges(footprint.get('reads', []))
            absolute_reads = tuple(dict.fromkeys((at, size) for _, at, size in footprint.get('absolute_reads', [])))
            for site in target['producer_call_sites']:
                plans[site, target['target']].add((writes, reads, absolute_reads))
    return plans


def indexed_source_sites(report, decoded):
    """Select actual calls in the proved producer entry, including opaque effects."""
    roots = {candidate['producer'] for candidate in report['candidates'] if 'ordinary_entry_frame' in candidate}
    plans = _indexed_call_plans(report)
    sites = {}
    for body in decoded['bodies']:
        if body['owner'] not in roots:
            continue
        for row in body['instructions']:
            if row['name'] != 'call':
                continue
            site, target = row['at'], row['target']
            options = plans.get((site, target), set())
            certified = len(options) == 1 and all(writes and reads for writes, reads, _ in options)
            sites[site] = (target, site + row['length'], int(certified))
    return [(site, *fields) for site, fields in sorted(sites.items())]


def indexed_source_call_frontier(body, certified_calls):
    """Find the first call barriers without walking through any callee."""
    instructions, graph = edges(body)
    pending = [body['owner']]
    visited, exits = set(), set()
    calls = []
    while pending:
        site = pending.pop()
        if site in visited:
            continue
        visited.add(site)
        row = instructions[site]
        if row['name'] == 'call':
            target = row['target']
            calls.append({'site': site, 'callee': target,
                          'has_access_recipe': (site, target) in certified_calls})
        elif graph[site]:
            pending.extend(graph[site])
        else:
            exits.add(site)
    return {'first_calls': sorted(calls, key=lambda call: call['site']),
            'reachable_exits_without_calls': sorted(exits)}


def render_indexed_call_writes(report, xbe_hash, config_hash):
    """Emit typed access recipes bound to the analyzed image and configuration."""
    plans = _indexed_call_plans(report)
    text = ['#pragma once', '#include "indexed_call_writes.h"', '#include <array>',
            '#include <string_view>', '', 'namespace temp_recomp::generated_indexed_writes {',
            f'inline constexpr std::string_view ImageSha256 = "{xbe_hash}";',
            f'inline constexpr std::string_view ConfigSha256 = "{config_hash}";', '']
    calls, accesses = [], []

    def emit_ranges(name, values):
        text.append(f'inline constexpr std::array<IndexedRegisterRange, {len(values)}> {name}{{{{')
        text.extend(f'    {{{reg}, {displacement}, {size}}},' for reg, displacement, size in values)
        text.append('}};')

    for (site, callee), footprints in sorted(plans.items()):
        write_options = {writes for writes, _, _ in footprints}
        if len(write_options) != 1:
            continue
        writes, = write_options
        if not writes:
            continue
        index = len(calls)
        emit_ranges(f'Writes{index}', writes)
        calls.append(f'    {{{site}, {callee}, Writes{index}}},')
        if len(footprints) == 1:
            (_, reads, absolute_reads), = footprints
            if reads:
                emit_ranges(f'Reads{index}', reads)
                fixed = ''
                if absolute_reads:
                    fixed = f', AbsoluteReads{index}'
                    text.append(f'inline constexpr std::array<IndexedGuestRange, {len(absolute_reads)}> AbsoluteReads{index}{{{{')
                    text.extend(f'    {{0x{address:X}u, {size}}},' for address, size in absolute_reads)
                    text.append('}};')
                accesses.append(f'    {{Calls[{index}], Reads{index}{fixed}}},')
    text.append(f'inline constexpr std::array<IndexedCallWrites, {len(calls)}> Calls{{{{')
    text.extend(calls)
    text.extend(['}};', f'inline constexpr std::array<IndexedCallAccesses, {len(accesses)}> Accesses{{{{'])
    text.extend(accesses)
    text.extend(['}};', '', '} // namespace temp_recomp::generated_indexed_writes', ''])
    return '\n'.join(text)
