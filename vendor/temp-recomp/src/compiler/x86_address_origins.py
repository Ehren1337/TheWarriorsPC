"""Bounded reaching definitions for x86 memory address roots.

This records address expressions and unresolved dependencies. Source loads,
merge points, opaque calls and induction recurrences are not range or alias
proofs. Ordinary segmented operands retain their segment in the result.
"""
from collections import deque

from compiler.gpu_bank_binding import edges
from compiler.gpu_leaf_effects import require, visible


class AddressOrigins:
    def __init__(self, body, offsets):
        self.instructions, graph = edges(body)
        self.entry = body['owner']
        require(not body['external_entries'] and not body['opaque_sites'] and
                self.instructions.keys()==offsets.keys(),'incomplete address-origin CFG')
        self.offsets = offsets
        self.incoming = {at:set() for at in graph}
        for at,targets in graph.items():
            for target in targets:
                self.incoming[target].add(at)

    def definitions(self, at, register, *, call_preserves=None):
        """Return reaching writers, opaque calls and entry live-ins."""
        work = deque(self.incoming[at])
        seen, results = set(), set()
        if at==self.entry:
            results.add(('entry',at))
        while work:
            pred = work.popleft()
            if pred in seen:
                continue
            seen.add(pred)
            instruction = self.instructions[pred]
            if instruction['name']=='call' and not (call_preserves and call_preserves(pred,register)):
                results.add(('call',pred))
            elif any(o['kind']=='reg' and o['reg']==register and o['write'] for o in instruction['operands']):
                results.add(('write',pred))
            else:
                if pred==self.entry:
                    results.add(('entry',pred))
                work.extend(self.incoming[pred]-seen)
        return tuple(sorted(results))

    def register(self, at, register, visited=()):
        if register==4:
            return ('frame',self.offsets[at])
        point = (at,register)
        if point in visited:
            return ('recurrence',at,register)
        if len(visited)>=12:
            return ('depth',at,register)
        definitions = self.definitions(at,register)
        if len(definitions)!=1:
            return ('alternatives',register,definitions)
        kind,writer = definitions[0]
        if kind!='write':
            return (kind,writer,register)
        instruction = self.instructions[writer]
        args = visible(instruction)
        if not args or args[0]['kind']!='reg' or args[0]['reg']!=register or args[0]['bits']!=32:
            return ('opaque_write',writer,register)
        path = visited+(point,)
        opcode = instruction['name']
        if opcode=='mov' and len(args)==2 and args[1]['bits']==32:
            return self.value(writer,args[1],path)
        if opcode=='lea' and len(args)==2 and args[1]['kind']=='mem':
            return self.address(writer,args[1],path,segment=False)
        if opcode in ('add','sub','imul') and len(args)>=2:
            return (opcode,*(self.value(writer,o,path) for o in args[-2:]))
        return ('opaque_write',writer,register)

    def value(self, at, op, visited=()):
        if op['kind']=='reg' and op['reg']>=0 and op['bits']==32:
            return self.register(at,op['reg'],visited)
        if op['kind']=='mem' and op['bits']==32:
            return ('load32',self.address(at,op,visited))
        if op['kind']=='imm':
            return ('literal',op['value'])
        return ('opaque_value',at)

    def address(self, at, op, visited=(), *, segment=True):
        require(op['kind']=='mem','missing memory operand')
        displacement = op['disp']
        terms = []
        for reg,scale in ((op['base'],1),(op['index'],op['scale'])):
            if reg<0:
                continue
            value = self.register(at,reg,visited)
            if value[0]=='literal':
                displacement += value[1]*scale
            else:
                terms.append((value,scale))
        return ('address',op['segment'] if segment else None,displacement,tuple(terms))
