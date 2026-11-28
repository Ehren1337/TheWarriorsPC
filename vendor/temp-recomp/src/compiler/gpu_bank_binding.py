"""Proof of a selected bank's acquire/pack/bind addressing contract.

The decoded graph supplies function roots, reachable instructions and direct
call identities. This proves address recipes and lexical call ordering. It
leaves all original calls in place and does not establish write exclusivity,
unknown-callee effects, physical mapping, observer closure or GPU admission.
"""
from dataclasses import dataclass

from compiler.gpu_leaf_effects import Refusal, require, visible

EAX, ECX, ESP, ESI, EDI = 0, 1, 4, 6, 7
MASK = (1 << 32) - 1


@dataclass(frozen=True)
class Value:
    terms: tuple = ()
    offset: int = 0

    @staticmethod
    def atom(kind, *args):
        return Value((((kind, *args), 1),))

    def plus(self, other):
        terms = dict(self.terms)
        for atom, factor in other.terms:
            terms[atom] = (terms.get(atom, 0) + factor) & MASK
        return Value(tuple(sorted(((atom, factor) for atom, factor in terms.items() if factor),
                                  key=lambda part: repr(part[0]))), (self.offset + other.offset) & MASK)

    def scale(self, factor):
        return Value(tuple((atom, amount*factor & MASK) for atom, amount in self.terms if amount*factor & MASK),
                     self.offset*factor & MASK)

    def member(self, kind):
        require(not self.offset and len(self.terms) == 1 and self.terms[0][1] == 1 and self.terms[0][0][0] == kind,
                'expected ' + kind + ' value')
        return self.terms[0][0][1:]


class Prefix:
    def __init__(self, memory=None, registers=None):
        self.regs = [Value.atom('register', n) for n in range(8)]
        if registers:
            for n, value in registers.items():
                self.regs[n] = value
        self.memory = dict(memory or {})
        self.writes = []
        self.comparison = None

    def address(self, op):
        require(op['kind'] == 'mem' and op['segment'] in ('ss','ds'), 'non-flat address')
        value = Value(offset=op['disp'] & MASK)
        for reg, scale in ((op['base'],1),(op['index'],op['scale'])):
            if reg >= 0:
                value = value.plus(self.regs[reg].scale(scale))
        return value

    def load(self, address):
        return self.memory.get(address, Value.atom('load', address))

    def read(self, op):
        if op['kind'] == 'imm':
            return Value(offset=op['value'] & MASK)
        require(op['bits'] == 32, 'partial operand')
        if op['kind'] == 'mem':
            return self.load(self.address(op))
        require(op['kind'] == 'reg' and 0 <= op['reg'] < 8, 'unsupported register')
        return self.regs[op['reg']]

    def store(self, address, value):
        self.memory[address] = value
        self.writes.append((address,value))

    def write(self, op, value):
        require(op['bits'] == 32, 'partial store')
        if op['kind'] == 'reg':
            self.regs[op['reg']] = value
        else:
            self.store(self.address(op),value)

    def step(self, i):
        args, opcode = visible(i), i['name']
        if opcode == 'mov':
            self.write(args[0],self.read(args[1]))
        elif opcode == 'lea':
            self.write(args[0],self.address(args[1]))
        elif opcode == 'push':
            value = self.read(args[0])
            self.regs[ESP] = self.regs[ESP].plus(Value(offset=MASK-3))
            self.store(self.regs[ESP],value)
        elif opcode == 'pop':
            value = self.load(self.regs[ESP])
            self.regs[ESP] = self.regs[ESP].plus(Value(offset=4))
            self.write(args[0],value)
        elif opcode in ('xor','add','sub','or'):
            left,right = map(self.read,args)
            if opcode == 'xor':
                require(left == right,'nonzero xor')
                value = Value()
            elif opcode == 'or':
                require(not right.terms,'nonliteral alias mask')
                value = Value.atom('or',left,right.offset)
            else:
                value = left.plus(right.scale(-1 if opcode == 'sub' else 1))
            self.write(args[0],value)
            self.comparison = None
        elif opcode == 'imul':
            left,right = map(self.read,args[-2:])
            value = left.scale(right.offset) if not right.terms else Value.atom('multiply',left,right)
            self.write(args[0],value)
            self.comparison = None
        elif opcode == 'cmp':
            self.comparison = tuple(map(self.read,args))
        elif opcode == 'test':
            left,right = map(self.read,args)
            require(left==right,'unsupported mask test in address prefix')
            self.comparison = (left,Value())
        elif opcode in ('sete','setz'):
            reg = args[0]['reg']
            require(args[0]['name'] in ('al','cl','dl','bl') and self.regs[reg] == Value() and self.comparison,
                    'selector is not a cleared low register')
            left,right = self.comparison
            if left == Value():
                left,right = right,left
            require(right == Value(),'selector is not comparison with zero')
            self.regs[reg] = Value.atom('zero',left)
        else:
            raise Refusal('unexpected prefix operation '+opcode)

    def pushed(self, count):
        return [self.load(self.regs[ESP].plus(Value(offset=i*4))) for i in range(count)]


def numeric(value, why):
    require(not value.terms,why)
    return value.offset


def difference(left,right):
    return numeric(left.plus(right.scale(-1)),'object-relative displacement')


def calls_to(body,target):
    return [i for i in body['instructions'] if i['name']=='call' and i['target']==target]


def execute(machine, instructions):
    for i in instructions:
        machine.step(i)
    return machine


def adjacent_tail(body, end, length):
    rows = body['instructions']
    position = rows.index(end)
    code = rows[max(0,position-length):position+1]
    require(len(code)==length+1 and all(a['at']+a['length']==b['at'] for a,b in zip(code,code[1:])),
            'discontinuous operand recipe')
    incoming = {right for left,right in body['edges'] if code[0]['at'] < right <= end['at'] and
                not (left<right and right-left==next((i['length'] for i in code if i['at']==left),0))}
    require(not incoming and not any(code[0]['at']<at<=end['at'] for at in body['external_entries']),
            'foreign entry into operand recipe')
    return code[:-1]


def leaves(body):
    return [i for i in body['instructions'] if i['name']=='ret']


def returns(body):
    counts = {visible(i)[0]['value'] if i['visible'] else 0 for i in leaves(body)}
    require(len(counts)==1,'inconsistent callee stack pop')
    return next(iter(counts))


def edges(body):
    by = {i['at']: i for i in body['instructions']}
    exits = {at:set() for at in by}
    for start,end in body['edges']:
        require(start in by and end in by,'external lexical edge')
        exits[start].add(end)
    for at, targets in exits.items():
        inst = by[at]
        after = at + inst['length']
        kind = inst['name']
        want = set() if kind=='ret' else {inst['target']} if kind=='jmp' else (
            {after,inst['target']} if kind.startswith('j') else {after})
        require(want==targets,'decoded control flow differs')
    return by,exits


def reachable(graph, start, stop=None):
    visited, work = set(), [start]
    while work:
        at=work.pop()
        if at==stop or at in visited:
            continue
        visited.add(at)
        work.extend(graph[at])
    return visited


def acquire_recipe(acquire,bodies):
    require(returns(acquire)==20 and not acquire['external_entries'],'acquire ABI')
    calls = [i for i in acquire['instructions'] if i['name']=='call']
    require(len(calls)>=2 and all(i['target'] in bodies for i in calls),'unresolved acquire dependencies')
    end = calls[-1]
    data = bodies[end['target']]
    require(len(data['instructions']) <= 12 and not data['external_entries'] and returns(data)==4,'resource data getter shape')
    machine=execute(Prefix(),data['instructions'][:-1])
    loaded,mask = machine.regs[EAX].member('or')
    data_address, = loaded.member('load')
    stack = Value.atom('register',ESP)
    resource = Value.atom('load',stack.plus(Value(offset=4)))
    data_disp = difference(data_address,resource)
    require(mask and (mask&(mask-1))==0 and 0 < data_disp <= 64,'unexpected resource alias or header field')
    by,graph=edges(acquire)
    require(not any(i['at'] in reachable(graph,acquire['owner'],end['at']) for i in leaves(acquire)),
            'acquire return bypasses resource pointer lookup')
    # Track ESP depth across both original wait branches. A call is opaque
    # except for its decoded stack cleanup. All actual calls stay original.
    depth={acquire['owner']:0}
    work=[acquire['owner']]
    while work:
        at=work.pop()
        i=by[at]; op=i['name']; n=depth[at]
        if op=='push': n-=4
        elif op=='pop': n+=4
        elif op=='call': n+=returns(bodies[i['target']])
        elif op=='ret': require(n==0,'wrong acquire return stack')
        else: require(not any(o['kind']=='reg' and o['reg']==ESP and o['write'] for o in visible(i)),
                      'non-affine acquire stack')
        for target in graph[at]:
            if target not in depth: depth[target]=n; work.append(target)
            else: require(depth[target]==n,'divergent acquire stack')
    start=end['at']+end['length']
    remaining=[i for i in acquire['instructions'] if i['at']>=start]
    require(remaining[-1]['name']=='ret' and all(a['at']+a['length']==b['at'] for a,b in zip(remaining,remaining[1:])),
            'nonlinear acquire output publication')
    relative_sp=stack.plus(Value(offset=depth[start]&MASK))
    result=Value.atom('resource_data')
    output=execute(Prefix(registers={ESP:relative_sp,EAX:result}),remaining[:-1])
    writes=[(address,value) for address,value in output.writes]
    out=Value.atom('load',stack.plus(Value(offset=16)))
    offset=Value.atom('load',stack.plus(Value(offset=8)))
    require(writes==[(out,result.plus(offset))],'acquire publishes different pointer or argument')
    # The single resource argument is loaded from the caller frame into the
    # saved resource register before any optional wait and then pushed intact.
    push=adjacent_tail(acquire,end,1)[0]
    require(push['name']=='push' and visible(push)[0]['kind']=='reg','resource getter argument')
    reg=visible(push)[0]['reg']
    writes_reg=[i for i in acquire['instructions'] if i['at']<end['at'] and any(op['kind']=='reg' and
                op['reg']==reg and op['write'] for op in visible(i))]
    load=one([i for i in writes_reg if end['at'] not in reachable(graph,acquire['owner'],i['at'])],
             'ambiguous or conditional resource holder assignment')
    after_load=reachable(graph,load['at']+load['length'],end['at'])
    require(not any(i['at'] in after_load for i in writes_reg),'resource holder is overwritten before lookup')
    require(load['name']=='mov' and visible(load)[1]['kind']=='mem' and visible(load)[1]['base']==ESP and
            depth[load['at']]+visible(load)[1]['disp']==4,'resource holder is not original argument')
    require(reg in (3,5,6,7),'resource holder is caller-clobbered')
    return {'acquire':acquire['owner'],'resource_data_getter':data['owner'],'resource_data_offset':data_disp,
            'canonical_alias_mask':mask,'opaque_acquire_calls':[i['target'] for i in calls[:-1]]}


def one(items,why):
    require(len(items)==1,why)
    return items[0]


def pack_recipe(body, bank_offset, record_offset, record_stride, pointer_offset):
    require(not body['external_entries'],'alternate packer entry')
    code=[]
    branches=[]
    for item in body['instructions']:
        if item['name'].startswith('j'):
            branches.append(item)
            if len(branches)==2:
                break
        else:
            code.append(item)
    require(len(branches)==2 and branches[0]['name'] in ('jg','jnle') and branches[1]['name']=='jle',
            'unknown packer entry guards')
    _,graph=edges(body)
    gate=branches[0]
    after_gate=[i for i in code if i['at']>gate['at']]
    require(after_gate and any(i['at'] in reachable(graph,gate['target']) for i in leaves(body)), 'packer refusal does not return')
    require(not any(i['at'] in reachable(graph,gate['target']) for i in after_gate),
            'packer refusal reaches admitted pointer formation')
    ordered=sorted(code+branches,key=lambda i:i['at'])
    require(ordered[0]['at']==body['owner'] and all(
        graph[a['at']]==({b['at'],gate['target']} if a==gate else {b['at']}) for a,b in zip(ordered,ordered[1:])),
        'packer prefix has unrelated control')
    machine=execute(Prefix(),[i for i in code if i['at']<gate['at']])
    require(machine.comparison is not None,'no decoded capacity operand')
    total,capacity=machine.comparison
    limit=numeric(capacity,'nonliteral packed capacity')
    require(total==machine.regs[EDI].plus(Value.atom('multiply',machine.regs[ECX],machine.regs[2])) and
            0<limit<=65535,'packed capacity is not original count plus row product')
    execute(machine,after_gate)
    root=Value.atom('register',EAX)
    active=Value.atom('load',root.plus(Value(offset=bank_offset)))
    record=root.plus(active.scale(record_stride)).plus(Value(offset=record_offset))
    output=Value.atom('load',record.plus(Value(offset=pointer_offset)))
    appended=machine.regs[EDI].plus(output.scale(-1))
    require(not appended.offset and len(appended.terms)==1 and appended.terms[0][0][0]=='load',
            'packer destination is not the acquired data plus an append offset')
    (term,stride),=appended.terms
    vertices=difference(term[1],record)
    require(0<stride<=256 and stride%4==0 and 0<vertices<record_stride,'invalid packed row layout')
    try:
        inputs = _packing_inputs(body, machine, branches[1], stride)
    except Refusal:
        inputs = None
    return stride,vertices,gate['at'],limit,inputs


def _packing_inputs(body, prefix, guard, output_stride):
    stack = Value.atom('register', ESP)

    def stack_load(value):
        address, = value.member('load')
        return difference(address, stack)

    columns = stack_load(prefix.regs[ECX])
    rows = stack_load(prefix.regs[2])
    source = stack_load(prefix.regs[5])
    require(returns(body) == 12 and sorted((columns, rows, source)) == [4, 8, 12] and
            prefix.comparison == (prefix.regs[ECX], Value()), 'unproved packer entry arguments')
    instructions, graph = edges(body)
    first = instructions.get(guard['at'] + guard['length'])
    require(first and first['name'] == 'mov', 'missing packet loop inputs')
    following = instructions.get(first['at'] + first['length'])
    require(following and following['name'] == 'mov', 'missing packet loop inputs')
    prior_writes = len(prefix.writes)
    seeded = execute(prefix, [first, following])
    require(len(seeded.writes) == prior_writes + 2, 'missing packet loop input stores')
    (source_slot, source_value), (count_slot, count_value) = seeded.writes[-2:]
    require(source_value == seeded.regs[5] and count_value == seeded.regs[ECX],
            'unexpected packet loop input stores')
    require(source_slot != count_slot and all(difference(slot, stack) >= MASK - 65535
                                              for slot in (source_slot, count_slot)),
            'packet loop inputs escaped private frame')
    inner_entry = following['at'] + following['length']
    require(all(graph[op['at']] == {op['at'] + op['length']} for op in (first, following)),
            'nonlinear packet loop inputs')

    def register_add(row, register, literal=None):
        ops = visible(row)
        if row['name'] != 'add' or len(ops) != 2:
            return None
        dest, src = ops
        if (dest['kind'] == 'reg' and dest['reg'] == register and dest['bits'] == 32 and
                src['kind'] == 'imm' and (literal is None or src['value'] == literal)):
            return src['value']
        return None

    def stack_tail(branch, count):
        try:
            return adjacent_tail(body, branch, count)
        except Refusal:
            return []

    record_advances, scalar_advances = set(), set()
    for branch in body['instructions']:
        if branch['name'] != 'jnz' or branch['target'] >= branch['at']:
            continue
        tail = stack_tail(branch, 6)
        if branch['target'] == inner_entry and [r['name'] for r in tail] == [
                'mov', 'mov', 'add', 'dec', 'mov', 'mov']:
            load_source, load_count, add, decrement, store_source, store_count = tail
            advance = register_add(add, ECX)
            if advance and visible(decrement)[0].get('reg') == EAX:
                state = Prefix(registers={ESP: seeded.regs[ESP]})
                execute(state, [load_source, load_count, add, store_source, store_count])
                expected = [(source_slot, Value.atom('load', source_slot).plus(Value(offset=advance))),
                            (count_slot, Value.atom('load', count_slot))]
                if state.writes == expected:
                    record_advances.add(advance)
        tail = stack_tail(branch, 4)
        if len(tail) == 4 and branch['target'] > inner_entry:
            advance = register_add(tail[0], 5)
            if advance and register_add(tail[1], EDI, output_stride) and tail[2]['name'] == 'dec':
                scalar_advances.add(advance)

    record_stride = one(sorted(record_advances), 'ambiguous packer record advance')
    row_stride = one(sorted(scalar_advances), 'ambiguous packer scalar advance')
    require(0 < row_stride <= record_stride <= 65536 and row_stride % 4 == record_stride % 4 == 0,
            'invalid prepared record strides')
    # This records the live input ABI and two cursor advances. A separate row
    # effect proof still supplies the GPU recipe for which these inputs are used.
    return {'object_register': EAX, 'column_slot': columns, 'row_slot': rows, 'source_slot': source,
            'source_row_stride': row_stride, 'source_record_stride': record_stride,
            'return_pop': returns(body)}


def analyze_bank_binding(report):
    bodies={body['owner']:body for body in report['bodies']}
    require(len(bodies)==len(report['bodies']),'duplicate decoded owner')
    outer,producer,packer,render=(bodies[report[k]] for k in ('outer','producer','packer','render'))
    require(not outer['external_entries'] and not render['external_entries'],'alternate outer or renderer entry')
    original=outer['instructions']
    first=one([i for i in original if i['name']=='call' and i['target'] not in (producer['owner'],render['owner'])],
              'expected one separate resource acquire')
    produce=one(calls_to(outer,producer['owner']),'ambiguous producer call')
    publish=one(calls_to(outer,render['owner']),'ambiguous renderer call')
    bind=one(calls_to(render,report['stream_bind']),'ambiguous stream source call')
    require(outer['owner']<=first['at']<produce['at']<publish['at'],'original acquire/produce/publish order')
    by,graph=edges(outer)
    prefix=[i for i in original if i['at']<first['at']]
    require(prefix[0]['at']==outer['owner'] and all(graph[a['at']]=={b['at']} for a,b in zip(prefix,prefix[1:]+[first])),
            'acquire prefix is not one entry path')
    staged=execute(Prefix(),prefix)
    handle,offset,length,output,flags=staged.pushed(5)
    require(offset==length==flags==Value(),'nonzero resource acquire arguments')
    handle_address,=handle.member('load')
    selector=[(at,value) for at,value in staged.writes if value==Value.atom('zero',Value.atom('load',at))]
    bank_address,bank_value=one(selector,'ambiguous alternating bank selector')
    holder=Value.atom('register',ESI)
    object_candidates=[(term[1],factor) for term,factor in bank_address.terms if term[0]=='load']
    object_address,factor=one(object_candidates,'bank owner root')
    require(factor==1,'scaled object root')
    root=Value.atom('load',object_address)
    owner_offset=difference(object_address,holder)
    bank_offset=difference(bank_address,root)
    record=handle_address.plus(root.scale(-1))
    require(len(record.terms)==1 and record.terms[0][0]==bank_value.terms[0][0], 'resource handle bank differs')
    record_stride=record.terms[0][1]
    record_offset=record.offset
    pointer_offset=difference(output,handle_address)
    require(0<record_stride<=1024 and 0<pointer_offset<record_stride and record_stride%4==0 and pointer_offset%4==0,
            'invalid selected bank row pointer')
    require(all(n<=4096 and n%4==0 for n in (owner_offset,bank_offset,record_offset)), 'invalid object field encoding')
    stack=Value.atom('register',ESP)
    clears=[]
    for address,value in staged.writes:
        if address==bank_address or address.terms==stack.terms:
            continue
        field=difference(address,handle_address)
        require(value==Value() and 0<field<record_stride and field%4==0 and field!=pointer_offset,
                'unrecognized original bank reset field')
        clears.append(field)
    require(len(set(clears))==len(clears) and not (record_offset<=bank_offset<record_offset+record_stride*2),
            'bank selector aliases a resource record')

    # The lexical body has no extra direct nonstack writes before renderer
    # publication. Original producer/callee operations remain opaque here.
    after=first['at']+first['length']
    admitted=reachable(graph,after,publish['at'])
    require(produce['at'] in admitted and not any(i['at'] in admitted for i in leaves(outer)),
            'producer or acquire path bypasses renderer')
    for at in admitted:
        i=by[at]
        require((i['name']=='call' and i['at']==produce['at']) or
            (i['name'] in ('mov','xor','cmp','inc','dec','lea','add','push','pop','nop','test') or i['name'].startswith('j')) and
            not any(op['kind']=='mem' and op['write'] or op['kind']=='reg' and op['reg']==ESI and op['write']
                    for op in visible(i)), 'unexpected direct producer-window effect')
    argument=adjacent_tail(outer,produce,1)[0]
    require(argument['name']=='push' and visible(argument)[0]['kind']=='reg' and visible(argument)[0]['reg']==ESI,
            'original producer root argument differs')
    outer_draw=execute(Prefix(),adjacent_tail(outer,publish,1))
    require(outer_draw.regs[EDI]==root,'draw receives a different object')

    draw=execute(Prefix(),adjacent_tail(render,bind,6))
    stream,resource,stride=draw.pushed(3)
    draw_root=Value.atom('register',EDI)
    selected=Value.atom('load',draw_root.plus(Value(offset=bank_offset)))
    draw_record=draw_root.plus(selected.scale(record_stride)).plus(Value(offset=record_offset))
    require(resource==Value.atom('load',draw_record),'stream source reads another bank or handle')

    packed_stride,vertex_count,gate,limit,inputs=pack_recipe(packer,bank_offset,record_offset,record_stride,pointer_offset)
    require(numeric(stride,'nonliteral stream stride')==packed_stride and vertex_count in clears,
            'bound stride or appended vertex count differs')
    pack_call=one(calls_to(producer,packer['owner']),'ambiguous packer invocation')
    caller=execute(Prefix(),adjacent_tail(producer,pack_call,6))
    caller_ptr,=caller.regs[EAX].member('load')
    caller_holder,=caller.regs[ECX].member('load')
    require(difference(caller_ptr,caller.regs[ECX])==owner_offset,'packer owner member differs')
    frame_offset=difference(caller_holder,stack)

    result=acquire_recipe(bodies[first['target']],bodies)
    if inputs is not None:
        source=caller.pushed(3)[(inputs['source_slot']-4)//4]
        if not source.terms and source.offset:
            result['packer_input'] = inputs | {'source_address': source.offset}
    return result | {'owner_offset':owner_offset,'bank_offset':bank_offset,'record_offset':record_offset,
        'record_stride':record_stride,'data_pointer_offset':pointer_offset,'vertex_count_offset':vertex_count,
        'reset_fields':sorted(clears),'stride':packed_stride,'capacity':limit,'stream':numeric(stream,'nonliteral stream slot'),
        'outer':outer['owner'],'acquire_site':first['at'],'producer_site':produce['at'],'render_site':publish['at'],
        'packer_site':pack_call['at'],'producer_frame_holder_offset':frame_offset,'packer_capacity_branch':gate,
        'stream_site':bind['at'],'gpu_admitted':False}
