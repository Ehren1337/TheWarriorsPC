"""Recover exact ESP offsets on every ordinary x86 control-flow path.

Call cleanup comes from decoded callee returns. This tracks the caller's
stack address on ordinary return only. It does not model memory effects,
callee register preservation, nonlocal returns, or pointer aliasing.
"""
from collections import deque

from compiler.gpu_bank_binding import edges, reachable, returns
from compiler.gpu_leaf_effects import require, visible


def _check_preserved_entry(body, bodies, instructions, graph):
    if 'preserved_entries' not in body:
        return
    preserved = body['preserved_entries']
    splits = body['fallthrough_splits']
    independent = (instructions.keys() & bodies.keys()) - {body['owner']}
    require(len(splits) <= 1 and preserved == [entry for _, entry in splits] and
            set(preserved) == independent,
            'invalid preserved-entry declaration')
    for site, entry in splits:
        require(site in instructions and entry in instructions and entry != body['owner'] and
                entry in bodies and graph[site] == {entry}, 'invalid preserved fallthrough edge')
        predecessor = instructions[site]
        require(predecessor['target'] == 0 and predecessor['at'] + predecessor['length'] == entry and
                predecessor['name'] not in ('call', 'ret') and not predecessor['name'].startswith('j'),
                'preserved entry lacks ordinary fallthrough')
        require({at for at, targets in graph.items() if entry in targets} == {site},
                'preserved entry has another predecessor')
        separate = {row['at']: row for row in bodies[entry]['instructions']}
        require(separate.get(entry) == instructions[entry], 'missing independent entry body')


def _callee_cleanup(callee, bodies):
    # An indirect call is still opaque to effects analysis. On an ordinary
    # return into this caller, the enclosing callee's own RET sets cleanup.
    ordinary_calls = callee.get('indirect_calls', [])
    require(set(callee['opaque_sites']) == set(ordinary_calls), 'opaque callee stack cleanup')
    if 'preserved_entries' in callee or ordinary_calls:
        instructions, graph = edges(callee)
        _check_preserved_entry(callee, bodies, instructions, graph)
        require(not callee['external_entries'] and
                reachable(graph, callee['owner']) == instructions.keys(),
                'incomplete callee cleanup paths')
        require(all(site in instructions and instructions[site]['name'] == 'call' and
                    not instructions[site]['target'] for site in ordinary_calls),
                'indirect call continuation differs')
    cleanup = returns(callee)
    require(0 <= cleanup <= 4096 and cleanup % 4 == 0, 'invalid callee cleanup')
    return cleanup


def _stack_delta(instruction, calls, cleanup):
    opcode = instruction['name']
    operands = visible(instruction)
    writes_sp = [o for o in instruction['operands']
                 if o['kind']=='reg' and o['reg']==4 and o['write']]
    if opcode == 'call':
        target = calls.get(instruction['at'])
        require(writes_sp and target and target==instruction['target'] and target in cleanup,
                'unknown call stack cleanup')
        return cleanup[target]
    if opcode in ('push','pop'):
        implicit_slot = [o for o in instruction['operands'][instruction['visible']:]
                         if o['kind']=='mem' and o['base']==4 and o['index']<0 and o['bits']==32]
        require(len(operands)==1 and len(implicit_slot)==1 and len(writes_sp)==1 and writes_sp[0]['bits']==32,
                'unsupported stack width or pop destination')
        require(not (opcode=='pop' and operands[0]['kind']=='reg' and operands[0]['reg']==4), 'pop writes ESP')
        return -4 if opcode=='push' else 4
    if opcode == 'ret' or not writes_sp:
        return 0
    if opcode in ('add','sub') and len(operands)==2:
        dest,source = operands
        require(dest['kind']=='reg' and dest['reg']==4 and dest['bits']==32 and source['kind']=='imm',
                'dynamic stack adjustment')
        return source['value'] if opcode=='add' else -source['value']
    if opcode=='lea' and len(operands)==2:
        dest,source = operands
        require(dest['kind']=='reg' and dest['reg']==4 and dest['bits']==32 and
                source['kind']=='mem' and source['base']==4 and source['index']<0,
                'dynamic stack address')
        return source['disp']
    require(False,'unsupported ESP write')


def trace_stack_offsets(body,bodies):
    """Return each instruction's signed ESP offset relative to function entry."""
    instructions,graph = edges(body)
    require(not body['external_entries'] and not body['opaque_sites'],'alternate or opaque stack path')
    _check_preserved_entry(body, bodies, instructions, graph)
    entry = body['owner']
    require(entry in instructions, 'missing stack entry')
    calls = {at: row['target'] for at, row in instructions.items() if row['name'] == 'call'}
    if 'calls' in body:
        reported = {edge['site']: edge['target'] for edge in body['calls'] if edge['kind'] == 'call'}
        require(calls == reported and len(calls) == len(body['calls']), 'tail or ambiguous stack transfer')
    targets = set(calls.values())
    require(0 not in targets and targets <= bodies.keys(), 'unknown call stack cleanup')
    cleanup = {target: _callee_cleanup(bodies[target], bodies) for target in sorted(targets)}
    pending = deque([entry])
    offsets = {entry:0}
    while pending:
        at = pending.popleft()
        instruction = instructions[at]
        before = offsets[at]
        after = before + _stack_delta(instruction,calls,cleanup)
        require(-65536 <= after <= 0,'ESP escapes the decoded frame')
        if instruction['name']=='ret':
            require(before==0,'return does not restore frame')
        for target in graph[at]:
            if target in offsets:
                require(offsets[target]==after,'conflicting stack offsets')
            else:
                offsets[target]=after
                pending.append(target)
    require(len(offsets)==len(instructions),'unreached stack instructions')
    return offsets
