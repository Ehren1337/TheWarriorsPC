"""Guard the original outer continuation while packed guest rows are deferred."""

import re

from compiler.gpu_bank_binding import ESP, edges
from compiler.gpu_leaf_effects import require, visible
from compiler.x86_indexed_render import render_call_guard


_REGISTERS = ('eax', 'ecx', 'edx', 'ebx', 'esp', 'ebp', 'esi', 'edi')
_CONTROL = {'dec', 'inc', 'add', 'cmp', 'nop', 'jmp', 'js', 'jns', 'jl', 'jle'}


def _reg32(operand):
    return (operand['kind'] == 'reg' and 0 <= operand['reg'] < len(_REGISTERS) and
            operand['name'] == _REGISTERS[operand['reg']] and operand['bits'] == 32)


def analyze_indexed_outer(body, producer_site, producer, renderer_site, renderer):
    """List touches between successive original calls, with opaque call barriers."""
    require(producer_site != renderer_site and producer != renderer,
            'indexed outer call boundaries must be distinct')
    require(not any(body.get(key) for key in ('opaque_sites', 'external_entries', 'preserved_entries')),
            'indexed outer has an opaque or alternate entry')
    instructions, graph = edges(body)
    require(len(instructions) == len(body['instructions']) and len(instructions) <= 128,
            'indexed outer extent is ambiguous or large')
    boundaries = {producer_site: producer, renderer_site: renderer}
    starts = []
    for site, callee in boundaries.items():
        call = instructions[site]
        resume = site + call['length']
        require(call['name'] == 'call' and call['target'] == callee and call['length'] == 5 and
                graph[site] == {resume}, 'indexed outer call boundary differs')
        starts.append(resume)

    visited, touched, exits = set(), [], set()
    pending = starts.copy()
    while pending:
        site = pending.pop()
        if site in visited:
            continue
        visited.add(site)
        row = instructions[site]
        opcode = row['name']
        require(row['address_width'] == row['stack_width'] == 32, 'non-32-bit indexed outer access')
        operands = visible(row)
        memory = [operand for operand in row['operands'] if operand['kind'] == 'mem']
        if site in boundaries:
            touched.append({'site': site, 'kind': 'call', 'callee': boundaries[site]})
            continue
        if opcode == 'mov':
            require(len(operands) == 2 and _reg32(operands[0]) and operands[0]['reg'] != ESP and
                    operands[0]['write'] and len(memory) == 1 and operands[1] == memory[0],
                    'unproved indexed outer move')
            source = memory[0]
            require(source['segment'] in ('ds', 'ss') and 0 <= source['base'] < len(_REGISTERS) and
                    source['index'] == -1 and source['scale'] == 0 and source['bits'] == 32 and
                    source['read'] and not source['write'] and -(1 << 31) <= source['disp'] < (1 << 32),
                    'unproved indexed outer load')
            touched.append({'site': site, 'kind': 'load', 'base': source['base'],
                            'displacement': source['disp'], 'register': operands[0]['reg']})
        elif opcode in ('push', 'pop', 'ret'):
            require(len(memory) == 1, 'unproved indexed outer stack operation')
            slot = memory[0]
            require(slot['segment'] == 'ss' and slot['base'] == ESP and slot['index'] == -1 and
                    slot['scale'] == slot['disp'] == 0 and slot['bits'] == 32 and
                    bool(slot['write']) == (opcode == 'push') and bool(slot['read']) == (opcode != 'push'),
                    'unproved indexed outer stack access')
            if opcode == 'ret':
                require(not operands and not graph[site], 'unproved indexed outer return')
                touched.append({'site': site, 'kind': 'return'})
                exits.add(site)
            else:
                require(len(operands) == 1 and _reg32(operands[0]) and operands[0]['reg'] != ESP,
                        'unproved indexed outer stack register')
                touched.append({'site': site, 'kind': opcode, 'register': operands[0]['reg']})
        else:
            require(opcode in _CONTROL and not memory and not any(
                operand['kind'] == 'reg' and operand['reg'] == ESP and operand['write']
                for operand in row['operands']), 'unproved indexed outer instruction')
        pending.extend(graph[site])

    require(len(exits) == 1 and boundaries.keys() <= visited, 'missing indexed outer continuation boundary')
    callees = [row['target'] for row in instructions.values() if row['name'] == 'call']
    return {'starts': starts, 'callees': sorted(callees),
            'accesses': sorted(touched, key=lambda item: item['site'])}


def guard_indexed_outer(body, plan, guarded_renderer=None):
    """Insert barriers only at matching original lowered instructions."""
    # Existing independent optimizer and hook passes can add calls between
    # instruction comments. An unproved host effect disqualifies this region.
    plain = re.sub(r'//[^\n]*', '', body)
    allowed = {'X86_FUNC', 'X86_LOAD_FLAGS', 'X86_MEM32', 'X86_PUSH32', 'X86_PARITY',
               'X86_BARRIER', 'if'}
    calls = re.findall(r'\b([a-zA-Z_]\w*)\s*\(', plain)
    require('#' not in plain and sorted(call for call in calls if call not in allowed) ==
            sorted(f'sub_{callee:08X}' for callee in plan['callees']),
            'unexpected effect in indexed outer lowering')

    def guard(statement):
        return '\n#if TEMP_RECOMP_NATIVE_INDEXED_PACKER\n    ' + statement + '\n#endif\n'

    for site in plan['accesses']:
        address, kind = site['site'], site['kind']
        comment = rf'^\t// {address:08X} [^\n]+\n'
        match = re.search(comment, body, re.M)
        require(match and len(re.findall(comment, body, re.M)) == 1, 'missing unique indexed outer access')
        start, end = match.span()
        if kind in ('call', 'return'):
            if kind == 'call':
                callee = site['callee']
                expected = f'\tX86_PUSH32(0x{address+5:X}u); sub_{callee:08X}(ctx, base);\n'
            else:
                expected = '\tctx.esp += 4; return;\n'
            require(body.startswith(expected, end), 'indexed outer boundary lowering differs')
            if kind == 'call':
                barrier = guard(render_call_guard(callee, callee == guarded_renderer))
            else:
                barrier = guard('temp_recomp::IndexedSourceCallScope::MaterializeBeforeOpaqueCall();')
            body = body[:start] + barrier + body[start:]
            continue

        reg = _REGISTERS[site['register']]
        if kind == 'push':
            prefix = f'\t{{ uint32_t v = (uint32_t)(ctx.{reg});'
            tail = ' X86_PUSH32(v); }\n'
            address_expression = 'uint32_t(ctx.esp - 4u)'
        elif kind == 'pop':
            prefix = '\t{'
            tail = f' uint32_t v = X86_MEM32(ctx.esp); ctx.esp += 4; ctx.{reg} = (uint32_t)(v); }}\n'
            address_expression = 'ctx.esp'
        else:
            require(kind == 'load', 'unknown indexed outer access kind')
            base = _REGISTERS[site['base']]
            displacement = site['displacement'] & 0xffffffff
            expr = f'ctx.{base}' + (f' + 0x{displacement:X}u' if displacement else '')
            prefix = f'\t{{ uint32_t ea = (uint32_t)({expr});'
            tail = f' ctx.{reg} = (uint32_t)(X86_MEM32(ea)); }}\n'
            address_expression = 'ea'
        require(body.startswith(prefix + tail, end), 'indexed outer access lowering differs')
        mid = end + len(prefix)
        barrier = guard(f'temp_recomp::IndexedSourceCallScope::MaterializeForAccess({address_expression}, 4u);')
        body = body[:mid] + barrier + body[mid:]
    return body
