"""Independent sparse word-broadcast analysis and GPU field selection.

Recognize decoded single-path machine loops without a backend import.

The result is a data mapping, never permission to omit canonical CPU stores.
The decoder adapter must supply complete prefix/entry/opaque metadata.
"""
import re

class Refusal(ValueError):
    pass

def require(value,message):
    if not value:
        raise Refusal(message)

def pointer(root,offset=0):
    return ('pointer',root,offset)

def is_pointer(value):
    return isinstance(value,tuple)and value[0]=='pointer'

def advanced(value,amount):
    require(is_pointer(value),'non-affine pointer/count update')
    offset=value[2]+amount
    require(-(1<<31)<=offset<(1<<31),'affine displacement overflow')
    return pointer(value[1],offset)

def analyze_broadcast(loop):
    require(not loop['blocked'],'foreign entry or opaque instruction')
    require(loop.get('instruction_envelope_checked')is True or loop.get('instruction_envelope_checked')==1,
            'unchecked instruction prefixes/address width')
    code=loop['instructions'];require(4<=len(code)<=512,'broadcast instruction budget')
    require(code[0]['at']==loop['header']and code[-1]['at']==loop['latch'],'loop endpoints')
    require(len({i['at']for i in code})==len(code),'duplicate instruction')
    for left,right in zip(code,code[1:]):
        require(left['at']+left['length']==right['at'],'nonlinear/missing loop instruction')
    latch=code[-1]
    require(latch['name']in('jnz','jne')and latch['target']==loop['header'],'nonzero recurrence latch')
    dec=code[-2];ops=dec['operands'][:dec['visible']]
    require(dec['name']=='dec'and len(ops)==1 and ops[0]['kind']=='reg'and ops[0]['bits']==32,'latch lacks decrement')
    counter=ops[0]['reg'];require(0<=counter<8 and counter!=4,'counter register')
    regs=[pointer(n)for n in range(8)];stores=[];loads=[]
    def reg(op):
        require(op['kind']=='reg'and op['bits']==32 and 0<=op['reg']<8,'non-word GPR')
        return regs[op['reg']]
    def address(op):
        require(op['kind']=='mem'and op.get('segment')in('ds','ss'),'segmented/unknown address')
        roots=[]
        for key,scale in(('base',1),('index',op.get('scale',0))):
            r=op.get(key,-1)
            if r<0:continue
            require(0<=r<8 and scale==1 and is_pointer(regs[r]),'loaded/scaled/non-affine address')
            roots.append(regs[r])
        require(len(roots)==1,'multiple/missing pointer roots')
        return advanced(roots[0],op['disp'])
    def read(op):
        if op['kind']=='reg':return reg(op)
        require(op['kind']=='mem'and op['bits']==32 and op['read']and not op['write'],'non-word copy load')
        p=address(op);loads.append((p[1],p[2]))
        return ('load',p[1],p[2])
    for i in code[:-1]:
        n=i['name'];ops=i['operands'][:i['visible']]
        require(n in('mov','lea','add','sub','inc','dec','nop'),'non-copy operation '+n)
        for op in i['operands'][i['visible']:]:
            if op.get('write'):
                require(op['kind']=='reg'and op.get('name')=='eflags','unmodelled implicit side effect')
        if n=='nop':require(not ops,'operand-bearing nop');continue
        require(ops,'missing destination');dst=ops[0]
        if dst['kind']=='mem':
            require(n=='mov'and len(ops)==2 and dst['bits']==32 and dst['write']and not dst['read'],'non-word copy store')
            p=address(dst);value=read(ops[1]);require(value[0]=='load','non-copy payload')
            stores.append({'destination_root':p[1],'destination_offset':p[2],'source_root':value[1],'source_offset':value[2]})
            continue
        reg(dst);r=dst['reg'];require(r!=4,'stack pointer mutation')
        if n=='mov':require(len(ops)==2,'MOV operand count');value=read(ops[1])
        elif n=='lea':require(len(ops)==2,'LEA operand count');value=address(ops[1])
        elif n in('add','sub'):
            require(len(ops)==2 and ops[1]['kind']=='imm','non-immediate cursor update')
            value=advanced(regs[r],ops[1]['value']*(1 if n=='add'else-1))
        else:
            require(len(ops)==1,'increment operand count');value=advanced(regs[r],1 if n=='inc'else-1)
        regs[r]=value
    require(stores and loads,'empty broadcast')
    sources={s['source_root']for s in stores};destinations={s['destination_root']for s in stores}
    require(len(sources)==len(destinations)==1,'multiple payload domains')
    source=sources.pop();destination=destinations.pop()
    require(len({source,destination,counter,4})==4,'source/destination/count/stack structural alias')
    require(regs[source]==pointer(source),'source cursor changes across recurrence')
    require(regs[counter]==pointer(counter,-1),'count not decremented exactly once')
    require(is_pointer(regs[destination])and regs[destination][1]==destination,'destination cursor not affine')
    stride=regs[destination][2];require(0<stride<(1<<31)and stride%4==0,'destination row stride')
    require(all(root==source for root,offset in loads),'additional non-payload memory read')
    require(set(loads)=={(s['source_root'],s['source_offset'])for s in stores},'additional non-output memory read')
    require(len({s['destination_offset']for s in stores})==len(stores),'duplicate destination field')
    source_origin=min(s['source_offset']for s in stores);destination_origin=min(s['destination_offset']for s in stores)
    fields=[]
    for s in sorted(stores,key=lambda s:s['destination_offset']):
        so=s['source_offset']-source_origin;do=s['destination_offset']-destination_origin
        require(so==do and do%4==0 and do+4<=stride,'shifted/overlapping row field mapping')
        fields.append(do)
    require(all(offset%4==0 for root,offset in loads),'unaligned source word displacement')
    return {'source_register':source,'destination_register':destination,'counter_register':counter,
            'source_origin_offset':source_origin,'destination_origin_offset':destination_origin,
            'stride':stride,'field_offsets':fields,'word_bytes':4,'gpu_admitted':False,
            'requirements':['positive bounded original recurrence count;equivalent zero-count entry guards',
                            'ordinary nonvolatile memory;complete no-wrap source/destination bounds and original alias checks',
                            'word-aligned normalized source/destination origins;immutable source words disjoint from every destination word',
                            'CPU registers/flags,canonical stores,all consumers and native resource ownership remain separate']}

def emit_field_selector(plan,function_name='broadcast_field'):
    require(re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]*',function_name or''),'shader function identifier')
    fields=plan['field_offsets'];stride=plan['stride']
    require(type(stride)is int and 0<stride<(1<<31),'selector stride')
    require(fields and len(fields)<=512 and all(type(n)is int for n in fields)and fields==sorted(set(fields))and all(type(n)is int and n>=0 and n%4==0 and n+4<=stride for n in fields),'selector fields')
    return 'bool '+function_name+'(uint offset){switch(offset){'+''.join('case '+str(n)+'u:'for n in fields)+'return true;default:return false;}}\n'
