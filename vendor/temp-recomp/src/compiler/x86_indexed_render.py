"""Keep deferred output observable inside an original renderer call graph."""

from collections import deque
import re

from compiler.gpu_bank_binding import calls_to, edges, reachable, returns
from compiler.gpu_leaf_effects import Refusal, require


_MEMORY = {'X86_MEM8': 1, 'X86_MEM16': 2, 'X86_MEM32': 4, 'X86_MEM64': 8,
           'X86_MEMF32': 4, 'X86_MEMF64': 8}
_LOCAL = {'X86_FUNC', 'X86_LOAD_FLAGS', 'X86_PARITY', 'X86_BARRIER', 'X86_PUSH32',
          'X87_ST', 'if', 'x87_push', 'x87_pop', 'x87_load32', 'x87_load64',
          'x87_store32', 'x87_store64', 'x87_prec', 'x87_compare', 'x87_status',
          'TEMP_XBE_CONSTANT_STORE', *_MEMORY}
_SITE = re.compile(r'^\t// ([0-9A-F]{8}) ', re.M)
_CALL = re.compile(r'^\tX86_PUSH32\(0x([0-9A-F]+)u\); sub_([0-9A-F]{8})\(ctx, base\);$', re.M)
_REPEAT = re.compile(r'^\t\{ x86_rep_(movs|stos)\(ctx, base, ([124])\); \}$', re.M)
_OPERAND = re.compile(r'\b(X86_MEM(?:8|16|32|64|F32|F64)|X86_PUSH32)\(')
_GUARD = 'temp_recomp::IndexedSourceCallScope::'


def recognize_renderer_fence(bodies, writer, submission):
    if not writer or not all(submission):
        return {}
    fence, kick, space = submission
    try:
        body = bodies[fence]
        calls = [row['target'] for row in body['instructions'] if row['name'] == 'call']
        sites = calls_to(bodies[writer['writer']], fence)
        if (len(sites) == 1 and sites[0]['at'] >= writer['publication']['commit_next'] and
                calls == [space, kick] and returns(body) == returns(bodies[space]) == 4):
            return {'fence': fence, 'kick': kick}
    except (Refusal, KeyError):
        pass
    return {}


def analyze_indexed_render(candidate, bodies, writer=None, submission=(0, 0, 0)):
    root = candidate['renderer']
    bind = candidate['bank']['stream_site']
    setup = candidate['prebind']['setup']
    binding = candidate['stream']['binding']
    release = candidate['stream']['release']
    boundary = recognize_renderer_fence(bodies, writer, submission)
    work, seen, plans = deque([root]), set(), {}
    while work and len(seen) < 96:
        owner = work.popleft()
        if owner in seen:
            continue
        seen.add(owner)
        body = bodies.get(owner)
        if not body or any(body.get(key) for key in
                           ('opaque_sites', 'external_entries', 'preserved_entries',
                            'indirect_calls', 'fallthrough_splits', 'stack_only_calls')):
            continue
        try:
            instructions, graph = edges(body)
            require(len(instructions) == len(body['instructions']) <= (320 if writer else 192) and
                    reachable(graph, owner) == instructions.keys() and
                    all(row['address_width'] == row['stack_width'] == 32
                        for row in instructions.values()), 'unproved renderer body')
        except (Refusal, KeyError):
            continue
        calls = [(row['at'], row['target'], row['at'] + row['length'])
                 for row in instructions.values() if row['name'] == 'call']
        if any(not target for _, target, _ in calls):
            continue
        # Only extend observation past stream binding for a recognized
        # dispatcher and writer. Resource release can invoke guest callbacks.
        children = [(at, target) for at, target, _ in calls
                    if target not in (release, submission[1]) and
                    (writer or owner != root or at <= bind)]
        plans[owner] = {'instructions': list(instructions), 'calls': calls,
                        'children': children}
        work.extend(target for _, target in children)
    require(root in plans and setup in plans, 'missing original renderer or setup body')
    return {'root': root, 'setup': setup, 'binding': binding, 'bodies': plans} | boundary


def inspect_render_lowering(body, plan):
    """Only plain original code and tracked guest-memory operations may run."""
    plain = re.sub(r'//[^\n]*', '', body)
    missing = set(re.findall(r'\b([A-Za-z_]\w*)\s*\(', _REPEAT.sub('', _CALL.sub('', plain)))) - _LOCAL
    require(not missing and '#' not in plain and
            not re.search(r'\bbase\b', _REPEAT.sub('', _CALL.sub('', plain))),
            'unproved host effect in renderer lowering')
    actual = []
    for match in _CALL.finditer(body):
        sites = list(_SITE.finditer(body, 0, match.start()))
        require(sites, 'renderer call has no instruction site')
        actual.append((int(sites[-1][1], 16), int(match[2], 16), int(match[1], 16)))
    require(actual == plan['calls'], 'renderer call lowering differs')


def render_call_guard(callee, guarded, stream=False, fence=False):
    if not guarded:
        return f'{_GUARD}MaterializeBeforeOpaqueCall();'
    name = f'sub_{callee:08X}'
    adapter = ''
    if stream:
        adapter = ', &temp_recomp_observed_stream_3925, 16u'
    elif fence:
        adapter = ', &temp_recomp_observed_fence_3925, 8u'
    return f'{_GUARD}PrepareGuardedCall(ctx.esp, &{name}, &__native_default_{name}{adapter});'


def _guarded(lines, original):
    return '#if TEMP_RECOMP_NATIVE_INDEXED_PACKER\n' + lines + '\n#else\n' + original + '\n#endif'


def _observe_operands(line):
    for op in reversed(list(_OPERAND.finditer(line))):
        depth, close = 1, op.end()
        while depth and close < len(line):
            depth += (line[close] == '(') - (line[close] == ')')
            close += 1
        require(not depth, 'unbalanced renderer memory expression')
        value = line[op.end():close - 1]
        if op[1] == 'X86_PUSH32':
            value = f'({_GUARD}MaterializeForAccess(uint32_t(ctx.esp - 4u), 4u), ({value}))'
        else:
            value = f'{_GUARD}GuardAddress({value}, {_MEMORY[op[1]]}u)'
        line = line[:op.end()] + value + line[close - 1:]
    return line


def guard_render_body(body, plan, guarded_callees, stream_binding=None, source_fence=None, native_kick=None):
    children = dict(plan['children'])
    calls = {at: target for at, target, _ in plan['calls']}
    site = None
    result = []
    for line in body.splitlines():
        inst = _SITE.match(line)
        if inst:
            site = int(inst[1], 16)
            if site in calls:
                target = calls[site]
                admitted = children.get(site) == target and target in guarded_callees
                if target == native_kick:
                    # Only the inspected fence's call can enter the native
                    # walker. Never allow the original MMIO kickoff here.
                    guard = (f'{_GUARD}PrepareGuardedCall(ctx.esp, &sub_{target:08X}, '
                             '&temp_recomp_observed_kick_3925);')
                else:
                    guard = render_call_guard(target, admitted, target == stream_binding, target == source_fence)
                result.extend(('#if TEMP_RECOMP_NATIVE_INDEXED_PACKER', '\t' + guard, '#endif'))
        elif not line.lstrip().startswith('//') and not _CALL.fullmatch(line):
            repeated = _REPEAT.fullmatch(line)
            if repeated:
                copying, width = repeated[1] == 'movs', repeated[2]
                stmt = f'{_GUARD}MaterializeForRepeatedAccess'
                observations = []
                if copying:
                    observations.append(f'\t{stmt}(ctx.esi, ctx.ecx, {width}u, ctx.df);')
                observations.append(f'\t{stmt}(ctx.edi, ctx.ecx, {width}u, ctx.df);')
                result.extend(('#if TEMP_RECOMP_NATIVE_INDEXED_PACKER', *observations, '#endif'))
            elif _OPERAND.search(line):
                line = _guarded(_observe_operands(line), line)
        result.append(line)
    return '\n'.join(result)
