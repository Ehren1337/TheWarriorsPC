"""Recognize the older XDK's cursor and sized push reservations."""

from compiler.gpu_leaf_effects import require, visible
from compiler.x86_stream_lifetime import _Routine, _mem, _reg


def recognize_push_reservation(body, refill):
    """Return the strict unsigned comparison and stack argument layout.

    The recognized caller still chooses the branch. A successful comparison
    does not establish the write extent, ring ownership, or observer safety.
    """
    routine = _Routine(body)
    eax, ecx, edx, esi = map(_reg, ('eax', 'ecx', 'edx', 'esi'))
    routine.step('mov', ecx, _mem(4, 4, 'ss'))
    routine.step('mov', eax, _mem(1, 0))
    require(len(routine.instructions) in (6, 12), 'unexpected push reservation body')
    sized = len(routine.instructions) == 12
    slack = 0
    if sized:
        routine.step('mov', edx, _mem(4, 8, 'ss'))
        routine.step('push', esi)
        routine.step('mov', esi, _mem(1, 4))
        operands = visible(routine.instructions[routine.pos])
        require(len(operands) == 2 and operands[1]['kind'] == 'imm', 'dynamic push threshold slack')
        slack = operands[1]['value']
        require(0 < slack <= 0x1000 and slack % 4 == 0, 'invalid push threshold slack')
        routine.step('add', esi, slack)
        routine.step('lea', edx, _mem(0, 0, index=2, scale=4))
        routine.step('cmp', edx, esi)
        routine.step('pop', esi)
    else:
        routine.step('cmp', eax, _mem(1, 4))
    routine.branch('jb', routine.pos + 2)
    require(routine.call() == refill, 'push reservation uses a different refill')
    popped = 8 if sized else 4
    routine.step('ret', popped)
    routine.done()
    return {'entry': body['owner'], 'refill': refill, 'popped': popped,
            'request_scale': 4 if sized else 0, 'limit_slack': slack}
