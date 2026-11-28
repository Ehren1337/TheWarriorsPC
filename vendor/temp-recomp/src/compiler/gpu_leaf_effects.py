"""Backend-independent effects for decoded private-stack x87 arithmetic leaves.

Input is a mapping with owner (entry address), blocked (foreign interior or opaque
metadata), and instructions. Each instruction carries at/name/length/target,
visible, operands, and flags_read/flags_write/flags_undefined. Operands describe
kind, bit width, read/write actions, GPR index/name, or memory base/index/scale/
displacement/segment. GPR order is EAX,ECX,EDX,EBX,ESP,EBP,ESI,EDI; non-GPR is -1.

The summary proves a bounded private stack effect and one consumed x87 input.
It does not prove arithmetic equivalence, live CPU state, memory ownership,
consumer closure, or authority to replace guest execution. Unsupported inputs
raise Refusal so the caller can retain its original path.
"""
import collections
import copy

class Refusal(Exception):
    pass

def require(value, message):
    if not value:
        raise Refusal(message)

def visible(i):
    return i['operands'][:i['visible']]

def pointer(root, offset=0):
    return ('root', root, offset)

def isptr(v):
    return isinstance(v, tuple) and v[0] == 'root'

def plus(v, n):
    if isptr(v):
        return pointer(v[1], v[2] + n)
    if v and v[0] == 'const':
        return ('const', v[1] + n & 4294967295)
    return ('add', v, ('const', n & 4294967295)) if v else None

def address(op, regs):
    require(op['kind'] == 'mem' and op['segment'] not in ('fs', 'gs'), 'unknown/segmented address')
    value = pointer(-1, op['disp'])
    for reg, scale in ((op['base'], 1), (op['index'], op['scale'])):
        if reg < 0:
            continue
        v = regs[reg]
        require(isptr(v), 'address depends on loaded/payload value')
        require(value[1] == -1 and scale == 1, 'multiple/scaled pointer roots')
        value = pointer(v[1], value[2] + v[2])
    return value

def successors(instructions):
    by = {i['at']: i for i in instructions}
    out = {}
    for at, i in by.items():
        n = i['name']
        following = at + i['length']
        if n == 'ret':
            out[at] = []
        elif n == 'jmp':
            require(i['target'] in by, 'external/indirect jump')
            out[at] = [i['target']]
        elif n.startswith('j'):
            require(i['target'] in by and following in by, 'unresolved conditional edge')
            out[at] = [following, i['target']]
        else:
            require(following in by, 'missing fallthrough')
            out[at] = [following]
    return (by, out)

def summarize_leaf(callee):
    require(not callee['blocked'], 'foreign interior entry or opaque metadata')
    instructions = callee['instructions']
    require(12 <= len(instructions) <= 128, 'leaf size')
    by, edges = successors(instructions)
    entry = callee['owner']
    require(entry in by, 'missing leaf entry')
    indegree = collections.Counter((to for values in edges.values() for to in values))
    ready = collections.deque([entry])
    states = {entry: {'regs': [pointer('g' + str(n)) for n in range(8)], 'cells': {}, 'defined': set(), 'tainted': set(), 'depth': 1, 'flags': 0}}
    states[entry]['regs'][4] = pointer('stack')
    ranges = {'stack': (0, 0)}
    writes = []
    returns = []
    visited = set()
    counts = collections.Counter()

    def locate(p, size, write):
        require(isptr(p) and p[1] in ranges, 'non-private stack access')
        lo, hi = ranges[p[1]]
        lo += p[2]
        hi += p[2] + size
        require(-2048 <= lo and hi <= 0, 'stack access reaches caller or return address')
        if write:
            writes.append((lo, hi))

    def no_cross_root_alias(s, p, size):
        require(isptr(p) and p[1] in ranges, 'non-private stack root')
        lo, hi = ranges[p[1]]
        lo += p[2]
        hi += p[2] + size
        for other, offset in s['defined']:
            if other == p[1]:
                continue
            otherlo, otherhi = ranges[other]
            otherlo += offset
            otherhi += offset + 1
            require(not (lo < otherhi and otherlo < hi), 'aligned/private stack roots may alias')

    def memwrite(s, p, size, value=None):
        no_cross_root_alias(s, p, size)
        locate(p, size, True)
        for k in list(s['cells']):
            if k[0] == p[1] and k[1] < p[2] + size and (p[2] < k[1] + 4):
                del s['cells'][k]
        s['defined'].update(((p[1], p[2] + n) for n in range(size)))
        for n in range(size):
            key = (p[1], p[2] + n)
            if isptr(value):
                s['tainted'].add(key)
            else:
                s['tainted'].discard(key)
        if size == 4:
            s['cells'][p[1], p[2]] = value

    def memread(s, p, size):
        no_cross_root_alias(s, p, size)
        locate(p, size, False)
        require(all(((p[1], p[2] + n) in s['defined'] for n in range(size))), 'incoming private stack bytes')
        return s['cells'].get((p[1], p[2])) if size == 4 else None

    def merge(a, b):
        require(a['depth'] == b['depth'], 'leaf x87 depth join')
        return {'regs': [x if x == y else None for x, y in zip(a['regs'], b['regs'])], 'cells': {k: v if v == b['cells'][k] else None for k, v in a['cells'].items() if k in b['cells']}, 'defined': a['defined'] & b['defined'], 'tainted': a['tainted'] | b['tainted'], 'depth': a['depth'], 'flags': a['flags'] & b['flags']}
    allowed = {'mov', 'lea', 'add', 'sub', 'and', 'xor', 'adc', 'sbb', 'test', 'cmp', 'push', 'pop', 'leave', 'ret', 'fld', 'fst', 'fstp', 'fistp', 'fild', 'fsubp', 'nop'}
    while ready:
        at = ready.popleft()
        require(at not in visited, 'leaf cycle')
        visited.add(at)
        i = by[at]
        s = copy.deepcopy(states[at])
        n = i['name']
        ops = visible(i)
        counts[n] += 1
        require(n in allowed or n.startswith('j'), 'opaque leaf operation ' + n)
        require(not i['flags_read'] & ~s['flags'], 'incoming leaf CPU flags')
        for op in i['operands'][i['visible']:]:
            if op['kind'] == 'reg' and op['read'] and (op['reg'] >= 0) and (op['reg'] != 4):
                value = s['regs'][op['reg']]
                require(not (isptr(value) and str(value[1]).startswith('g')) or n == 'leave', 'implicit incoming scalar dependency')
        if n == 'push':
            require(len(ops) == 1 and ops[0]['kind'] == 'reg' and (ops[0]['bits'] == 32), 'unmodelled push')
            s['regs'][4] = plus(s['regs'][4], -4)
            memwrite(s, s['regs'][4], 4, s['regs'][ops[0]['reg']])
        elif n == 'pop':
            require(len(ops) == 1 and ops[0]['kind'] == 'reg' and (ops[0]['bits'] == 32), 'unmodelled pop')
            s['regs'][ops[0]['reg']] = memread(s, s['regs'][4], 4)
            s['regs'][4] = plus(s['regs'][4], 4)
        elif n == 'leave':
            s['regs'][4] = s['regs'][5]
            s['regs'][5] = memread(s, s['regs'][4], 4)
            s['regs'][4] = plus(s['regs'][4], 4)
        elif n == 'ret':
            require(not ops, 'callee cleans arguments')
            require(s['regs'][4] == pointer('stack') and s['depth'] == 0, 'leaf return stack mismatch')
            require(all((s['regs'][r] == pointer('g' + str(r)) for r in (3, 5, 6, 7))), 'callee loses preserved register')
            returns.append(s)
        else:
            for op in ops:
                if op['kind'] == 'reg' and op['read'] and (op['reg'] >= 0):
                    value = s['regs'][op['reg']]
                    if isptr(value):
                        require(value[1] in ranges or n in ('mov', 'lea'), 'leaf reads incoming scalar register')
                        if str(value[1]).startswith('g'):
                            require(n == 'mov' and op is ops[0] and op['write'], 'incoming scalar dependency')
                if op['kind'] == 'mem' and n != 'lea':
                    p = address(op, s['regs'])
                    size = op['bits'] // 8
                    if op['read']:
                        value = memread(s, p, size)
                        restore = n == 'mov' and ops[0]['kind'] == 'reg' and (ops[0]['bits'] == 32) and (ops[0]['reg'] in (3, 4, 5, 6, 7)) and isptr(value)
                        require(restore or not any(((p[1], p[2] + b) in s['tainted'] for b in range(size))), 'private memory exposes incoming pointer/scalar bits')
                    if op['write']:
                        memwrite(s, p, size, s['regs'][ops[1]['reg']] if n == 'mov' and len(ops) > 1 and (ops[1]['kind'] == 'reg') else None)
            for op in ops:
                if op['kind'] == 'reg' and op['name'].startswith('st'):
                    require(int(op['name'][2:]) < s['depth'], 'leaf incoming x87 operand')
            if n in ('fld', 'fild'):
                s['depth'] += 1
            elif n in ('fstp', 'fistp'):
                require(s['depth'] >= 1, 'x87 leaf underflow')
                s['depth'] -= 1
            elif n == 'fsubp':
                require(s['depth'] >= 2, 'x87 leaf binary underflow')
                s['depth'] -= 1
            elif n == 'fst':
                require(s['depth'] >= 1, 'x87 leaf empty store')
            if ops and ops[0]['kind'] == 'reg' and ops[0]['write'] and (ops[0]['reg'] >= 0):
                dst = ops[0]['reg']
                old = s['regs'][dst]
                value = None
                if n == 'mov' and ops[0]['bits'] == 32:
                    src = ops[1]
                    if src['kind'] == 'reg':
                        value = s['regs'][src['reg']]
                    elif src['kind'] == 'mem':
                        value = memread(s, address(src, s['regs']), 4)
                elif n == 'lea':
                    value = address(ops[1], s['regs'])
                elif n in ('add', 'sub') and ops[1]['kind'] == 'imm' and isptr(old):
                    value = plus(old, ops[1]['value'] * (1 if n == 'add' else -1))
                elif n == 'and' and dst == 4 and (ops[1]['kind'] == 'imm'):
                    mask = ops[1]['value'] & 4294967295
                    alignment = (~mask & 4294967295) + 1
                    require(alignment and alignment <= 256 and (alignment & alignment - 1 == 0) and isptr(old) and (old[1] in ranges), 'unbounded stack alignment')
                    lo, hi = ranges[old[1]]
                    bounds = (lo + old[2] - alignment + 1, hi + old[2])
                    name = 'aligned-' + str(at)
                    require(name not in ranges or ranges[name] == bounds, 'inconsistent stack alignment')
                    ranges[name] = bounds
                    value = pointer(name)
                if dst in (4, 5):
                    require(isptr(value), 'opaque stack/frame mutation')
                s['regs'][dst] = value
        require(0 <= s['depth'] <= 8, 'leaf x87 stack size')
        s['flags'] = (s['flags'] | i['flags_write']) & ~i['flags_undefined']
        for to in edges[at]:
            states[to] = merge(states[to], s) if to in states else copy.deepcopy(s)
            indegree[to] -= 1
            if indegree[to] == 0:
                ready.append(to)
    require(len(visited) == len(by) and returns, 'leaf cycle/unreachable coverage')
    require(counts['fistp'] and counts['fild'] and counts['fld'] and writes, 'not a private-stack x87 conversion leaf')
    require(all((s['regs'][r] is None for s in returns for r in (0, 1, 2))), 'unmodelled conversion return dependency')
    return {'owner': callee['owner'], 'preserved_gpr': [3, 5, 6, 7], 'clobbered_gpr': [0, 1, 2], 'x87_inputs': 1, 'x87_consumed': 1, 'private_stack_write_min': min((x[0] for x in writes)), 'private_stack_write_end': max((x[1] for x in writes)), 'arithmetic_lowered': False, 'scope': 'Bounded private-stack/register/FP-depth effects only. Original call result stays an opaque expression;not GPU replacement authority.'}
