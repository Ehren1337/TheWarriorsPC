"""Emit arithmetic-output HLSL from a structurally qualified x87 leaf.

The input schema and admission limits are defined by gpu_leaf_effects. The
caller supplies the listed binary64-model shader primitives; their arithmetic
and control modes require separate qualification. HLSL uses Shader Model 6.0
integer64 operations and binary64 arithmetic. Structured DAG expansion has a
bounded budget; structured=False emits the compact state machine instead.

Only EAX/EDX arithmetic results are generated. CPU status, exceptions, stale FP
slots, surrounding state, aliases and resource publication are not replaced.
Returned metadata always keeps gpu_admitted=False. No title identity, address
or SDK version selects a leaf. A frontend must supply complete decoded CFG,
foreign-entry and opaque-operation metadata before using this emitter.
"""
import collections
import copy
import re
from .gpu_leaf_effects import Refusal, require, summarize_leaf, successors, visible

def lower_gpu_leaf(callee, *, function_name, structured=True, max_expansion=2048):
    require(isinstance(function_name, str) and re.fullmatch('[A-Za-z_][A-Za-z0-9_]*', function_name), 'invalid shader function name')
    require(isinstance(structured, bool), 'structured must be boolean')
    require(isinstance(max_expansion, int) and 0 < max_expansion <= 1048576, 'invalid expansion limit')
    summary = summarize_leaf(callee)
    by, edges = successors(callee['instructions'])
    index = {at: n for n, at in enumerate(sorted(by))}
    entry = callee['owner']
    entry_sp = ((-summary['private_stack_write_min'] + 15) // 16 + 1) * 16
    initial = {'regs': [None] * 8, 'memory': {}, 'depth': 1}
    initial['regs'][4] = entry_sp
    initial['regs'][5] = entry_sp + 256
    incoming = collections.Counter((x for xs in edges.values() for x in xs))
    states = {entry: initial}
    ready = collections.deque([entry])
    facts = {}
    visited = set()
    slots = set()
    while ready:
        at = ready.popleft()
        i = by[at]
        s = copy.deepcopy(states[at])
        n = i['name']
        ops = visible(i)
        depth = s['depth']
        mem = {}
        for k, op in enumerate(ops):
            if op['kind'] == 'mem':
                require(op['base'] >= 0 and s['regs'][op['base']] is not None and (op['index'] < 0), 'nonconstant private address')
                addr = s['regs'][op['base']] + op['disp']
                require(addr >= 0 and addr % 4 == 0 and (op['bits'] in (32, 64)), 'unaligned/unsupported private operand')
                mem[k] = addr
                slots.update(range(addr, addr + op['bits'] // 8, 4))
        if n == 'push':
            s['regs'][4] -= 4
            slots.add(s['regs'][4])
            mem[-1] = s['regs'][4]
            s['memory'][s['regs'][4]] = s['regs'][ops[0]['reg']]
        elif n == 'pop':
            mem[-1] = s['regs'][4]
            slots.add(mem[-1])
            s['regs'][ops[0]['reg']] = s['memory'].get(mem[-1])
            s['regs'][4] += 4
        elif n == 'leave':
            s['regs'][4] = s['regs'][5]
            require(s['regs'][4] in s['memory'], 'unknown saved frame')
            mem[-1] = s['regs'][4]
            s['regs'][5] = s['memory'][mem[-1]]
            s['regs'][4] += 4
        elif n in ('fld', 'fild'):
            s['depth'] += 1
        elif n in ('fstp', 'fistp', 'fsubp'):
            s['depth'] -= 1
        elif ops and ops[0]['kind'] == 'reg' and ops[0]['write'] and (ops[0]['reg'] >= 0):
            dst = ops[0]['reg']
            value = None
            if n == 'mov':
                src = ops[1]
                if src['kind'] == 'reg':
                    value = s['regs'][src['reg']]
                elif src['kind'] == 'imm':
                    value = src['value'] & 4294967295
                elif src['kind'] == 'mem':
                    value = s['memory'].get(mem[1])
            elif n in ('add', 'sub', 'and') and s['regs'][dst] is not None and (ops[1]['kind'] == 'imm'):
                a, b = (s['regs'][dst], ops[1]['value'] & 4294967295)
                value = (a + b if n == 'add' else a - b if n == 'sub' else a & b) & 4294967295
            s['regs'][dst] = value
        facts[at] = {'depth': depth, 'memory': mem, 'before': states[at], 'after': s}
        visited.add(at)
        for to in edges[at]:
            if to not in states:
                states[to] = copy.deepcopy(s)
            else:
                a = states[to]
                require(a['depth'] == s['depth'], 'lowering x87 join')
                a['regs'] = [x if x == y else None for x, y in zip(a['regs'], s['regs'])]
                a['memory'] = {k: v if v == s['memory'][k] else None for k, v in a['memory'].items() if k in s['memory']}
            incoming[to] -= 1
            if incoming[to] == 0:
                ready.append(to)
    require(len(visited) == len(by), 'non-DAG conversion graph')
    slot = {at: 'm' + str(n) for n, at in enumerate(sorted(slots))}

    def reg(k):
        return 'r' + str(k)

    def read(op, info, k):
        if op['kind'] == 'imm':
            return str(op['value'] & 4294967295) + 'u'
        if op['kind'] == 'reg':
            require(op['bits'] == 32, 'partial leaf GPR')
            return reg(op['reg'])
        require(op['kind'] == 'mem' and op['bits'] == 32, 'leaf integer width')
        return slot[info['memory'][k]]
    lines = ['uint2 ' + function_name + '(double argument,uint rc,inout uint failure){', ' uint r0=0u,r1=0u,r2=0u,r3=0u,r4=' + str(entry_sp) + 'u,r5=' + str(entry_sp + 256) + 'u,r6=0u,r7=0u;', ' uint cf=0u,zf=0u,sf=0u,of=0u,pf=0u;', ' precise double ' + ','.join(('f' + str(k) + '=0.0L' for k in range(8))) + ';f0=argument;', ' uint ' + ','.join((name + '=0u' for name in slot.values())) + ';', ' uint pc=' + str(index[entry]) + 'u;', ' [loop]for(uint step=0u;step<' + str(len(by) + 1) + 'u;++step){switch(pc){']
    bodies = {}
    for at in sorted(by):
        i = by[at]
        n = i['name']
        ops = visible(i)
        info = facts[at]
        d = info['depth']
        memory = info['memory']
        code = []
        following = at + i['length']
        nextpc = index.get(following)
        if n == 'push':
            code = [slot[memory[-1]] + '=' + reg(ops[0]['reg']) + ';', f"r4={info['after']['regs'][4]}u;"]
        elif n == 'pop':
            code = [reg(ops[0]['reg']) + '=' + slot[memory[-1]] + ';', f"r4={info['after']['regs'][4]}u;"]
        elif n == 'leave':
            code = [f"r4={info['after']['regs'][4]}u;", reg(5) + '=' + slot[memory[-1]] + ';']
        elif n == 'ret':
            code = ['return uint2(r0,r2);']
        elif n == 'fld':
            require(ops[0]['kind'] == 'reg' and ops[0]['name'].startswith('st'), 'unmodelled leaf fld')
            code = [f"f{d}=f{d - 1 - int(ops[0]['name'][2:])};"]
        elif n in ('fst', 'fstp'):
            if ops[0]['kind'] == 'mem':
                require(ops[0]['bits'] == 32, 'leaf float store width')
                code = [slot[memory[0]] + f'=narrow_bits(uint2(uint(raw64(f{d - 1})),uint(raw64(f{d - 1})>>32u)),rc);']
            else:
                require(ops[0]['name'].startswith('st'), 'unmodelled leaf fst')
                code = [f"f{d - 1 - int(ops[0]['name'][2:])}=f{d - 1};"]
        elif n == 'fistp':
            require(ops[0]['kind'] == 'mem' and ops[0]['bits'] == 64, 'leaf integer store width')
            addr = memory[0]
            code = [f'uint64_t converted=to_signed64(f{d - 1},rc);', slot[addr] + '=uint(converted);', slot[addr + 4] + '=uint(converted>>32u);']
        elif n == 'fild':
            require(ops[0]['kind'] == 'mem' and ops[0]['bits'] == 64, 'leaf integer load width')
            addr = memory[0]
            code = [f'f{d}=signed64_to_double((uint64_t({slot[addr + 4]})<<32u)|{slot[addr]});']
        elif n == 'fsubp':
            require(d >= 2, 'leaf subtract depth')
            code = [f'f{d - 2}=subtract64(f{d - 2},f{d - 1});']
        elif n == 'mov':
            dest = reg(ops[0]['reg']) if ops[0]['kind'] == 'reg' else slot[memory[0]]
            code = [dest + '=' + read(ops[1], info, 1) + ';']
        elif n in ('and', 'xor', 'or', 'test', 'cmp', 'add', 'sub', 'adc', 'sbb'):
            left, right = (read(ops[0], info, 0), read(ops[1], info, 1))
            code = ['uint a=' + left + ',b=' + right + ',carry=cf,value;']
            if n in ('add', 'adc'):
                code += ['uint64_t full=uint64_t(a)+uint64_t(b)' + ('+carry' if n == 'adc' else '') + ';value=uint(full);cf=uint(full>>32u);of=((a^value)&(b^value))>>31u;']
            elif n in ('sub', 'sbb', 'cmp'):
                code += ['value=a-b' + ('-carry' if n == 'sbb' else '') + ';cf=uint(uint64_t(a)<uint64_t(b)' + ('+carry' if n == 'sbb' else '') + ');of=((a^b)&(a^value))>>31u;']
            else:
                symbol = '&' if n in ('and', 'test') else '^' if n == 'xor' else '|'
                code += ['value=a' + symbol + 'b;cf=of=0u;']
            code += ['zf=uint(value==0u);sf=value>>31u;pf=uint((countbits(value&255u)&1u)==0u);']
            if n not in ('test', 'cmp'):
                code += [left + '=value;']
        elif n in ('jz', 'jnz', 'jns', 'js', 'jmp'):
            condition = {'jz': 'zf!=0u', 'jnz': 'zf==0u', 'jns': 'sf==0u', 'js': 'sf!=0u'}
            target = index[i['target']]
            code = ['pc=' + str(target) + 'u;'] if n == 'jmp' else ['pc=(' + condition[n] + ')?' + str(target) + 'u:' + str(nextpc) + 'u;']
            nextpc = None
        elif n == 'nop':
            pass
        else:
            raise Refusal('unsupported shader leaf operation ' + n)
        bodies[at] = [statement for statement in code if not statement.startswith('pc=')]
        if nextpc is not None:
            code += ['pc=' + str(nextpc) + 'u;']
        lines += ['case ' + str(index[at]) + 'u:{' + ' '.join(code) + 'break;}']
    lines += ['default:failure|=1u;return uint2(0u,0u);', '}}', 'failure|=2u;return uint2(0u,0u);', '}']
    if structured:
        emitted = 0

        def block(at, active):
            nonlocal emitted
            emitted += 1
            require(emitted <= max_expansion, 'structured graph expansion budget')
            require(at not in active, 'structured graph cycle')
            active = active | {at}
            i = by[at]
            n = i['name']
            following = at + i['length']
            text = '{' + ''.join(bodies[at]) + '}\n'
            if n == 'ret':
                return text
            if n == 'jmp':
                return text + block(i['target'], active)
            if n.startswith('j'):
                conditions = {'jz': 'zf!=0u', 'jnz': 'zf==0u', 'jns': 'sf==0u', 'js': 'sf!=0u'}
                require(n in conditions, 'unmodelled structured predicate')
                return text + 'if(' + conditions[n] + '){\n' + block(i['target'], active) + '}else{\n' + block(following, active) + '}\n'
            return text + block(following, active)
        declarations = lines[:5]
        lines = declarations + [block(entry, set()), '}']
    return ('\n'.join(lines), {'owner': entry, 'instruction_cases': len(by), 'maximum_steps': len(by) + 1, 'private_words': len(slot), 'function': function_name, 'lowering': 'structured DAG branches' if structured else 'bounded state machine', 'gpu_admitted': False, 'required_primitives': ['raw64', 'narrow_bits', 'to_signed64', 'signed64_to_double', 'subtract64']})
