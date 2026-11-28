"""Recover register calls that conditionally resolve to loader-bound imports."""

from compiler.gpu_bank_binding import edges, reachable
from compiler.gpu_leaf_effects import visible
from compiler.x86_address_origins import AddressOrigins


def _load_slot(instruction, register):
    operands = visible(instruction)
    if instruction['name'] != 'mov' or len(operands) != 2:
        return None
    destination, source = operands
    if (destination['kind'] == 'reg' and destination['reg'] == register and
        destination['bits'] == 32 and source['kind'] == 'mem' and
        source['bits'] == 32 and source['segment'] == 'ds' and
        source['base'] < 0 and source['index'] < 0):
        return source['disp']
    return None


def recover_kernel_register_calls(body, imports, preserved_ordinals):
    """Return conditional site bindings using the image's import-slot map.

    Only include ordinals whose current handlers preserve EBX/EBP/ESI/EDI.
    Callers must verify live slot values when inferring earlier execution
    and the actual register target before relying on any inferred effect.
    This never replaces the indirect call or rules out another ABI route.
    """
    instructions, graph = edges(body)
    origins = AddressOrigins(body, dict.fromkeys(instructions, 0))
    eligible = {slot: ordinal for slot, ordinal in imports.items()
                if ordinal in preserved_ordinals}
    candidates = {}
    for site in reachable(graph, body['owner']):
        instruction = instructions[site]
        if instruction['name'] != 'call' or instruction['target']:
            continue
        args = visible(instruction)
        if (len(args) == 1 and args[0]['kind'] == 'reg' and
            args[0]['bits'] == 32 and args[0]['reg'] in (0, 1, 2, 3, 5, 6, 7)):
            candidates[site] = args[0]['reg']

    # Start with possible verified imports and remove unproved calls until
    # the set is closed. This handles a retry loop through a nonvolatile
    # target without accepting cycles lacking a reaching load from a slot.
    def preserves(site, register):
        return register in (3, 5, 6, 7) and site in candidates

    while candidates:
        bindings = {}
        for site, register in candidates.items():
            definitions = origins.definitions(site, register, call_preserves=preserves)
            if not definitions or any(kind != 'write' for kind, _ in definitions):
                continue
            slots = {_load_slot(instructions[at], register) for _, at in definitions}
            if len(slots) != 1:
                continue
            slot, = slots
            if slot in eligible:
                bindings[site] = {'slot': slot, 'ordinal': eligible[slot],
                                  'register': register,
                                  'loads': sorted(at for _, at in definitions)}
        if len(bindings) == len(candidates):
            return bindings
        candidates = {site: candidates[site] for site in bindings}
    return {}
