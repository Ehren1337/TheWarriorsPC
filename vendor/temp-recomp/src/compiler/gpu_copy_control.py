"""Independent integer control lowering around a qualified broadcast region.

Only data mapping and dead-continuation effects are established here. Bounded
execution,ordinary memory,canonical visibility and resource ownership are caller
requirements;plans never authorize a GPU replacement by themselves.
"""
import re
from compiler.gpu_broadcast_copy import analyze_broadcast,Refusal,require

FLAG_MASK=0x8c5  # CF,PF,ZF,SF,OF
CONDITIONS={'jz':'zf!=0u','je':'zf!=0u','jnz':'zf==0u','jne':'zf==0u',
 'jl':'sf!=of','jnge':'sf!=of','jge':'sf==of','jnl':'sf==of',
 'jle':'zf!=0u||sf!=of','jng':'zf!=0u||sf!=of','jg':'zf==0u&&sf==of','jnle':'zf==0u&&sf==of',
 'jb':'cf!=0u','jnae':'cf!=0u','jae':'cf==0u','jnb':'cf==0u',
 'jbe':'cf!=0u||zf!=0u','jna':'cf!=0u||zf!=0u','ja':'cf==0u&&zf==0u','jnbe':'cf==0u&&zf==0u',
 'js':'sf!=0u','jns':'sf==0u','jp':'pf!=0u','jpe':'pf!=0u','jnp':'pf==0u','jpo':'pf==0u'}
OPERATIONS={'mov','lea','push','pop','ret','add','sub','inc','dec','imul','shl','test','cmp','nop','jmp'}|set(CONDITIONS)
def visible(i):return i['operands'][:i['visible']]
def graph(function):
    code=function['instructions'];by={i['at']:i for i in code}
    require(len(by)==len(code)and function['owner']in by,'duplicate/missing owner instruction')
    edges={}
    for at,i in by.items():
        n=i['name'];following=at+i['length']
        require(n in OPERATIONS,'unsupported integer control operation '+n)
        if n=='ret':targets=[]
        elif n=='jmp':targets=[i['target']]
        elif n in CONDITIONS:targets=[following,i['target']]
        else:targets=[following]
        require(all(t in by for t in targets),'unresolved control edge')
        edges[at]=set(targets)
    require({(a,b)for a,bs in edges.items()for b in bs}=={tuple(e)for e in function['edges']},'decoder CFG mismatch')
    reached=set();work=[function['owner']]
    while work:
        at=work.pop()
        if at in reached:continue
        reached.add(at);work.extend(edges[at])
    require(reached==set(by),'unreachable owner instructions')
    return by,edges
def effects(i):
    reads=writes=0
    for op in i['operands']:
        if op['kind']=='reg'and op['reg']>=0:
            if op['read']:reads|=1<<op['reg']
            if op['write']and op['bits']==32:writes|=1<<op['reg']
        elif op['kind']=='mem':
            for key in('base','index'):
                if op[key]>=0:reads|=1<<op[key]
    n=i['name'];flag_reads=0
    if n in CONDITIONS:
        condition=CONDITIONS[n]
        for name,mask in(('cf',1),('pf',4),('zf',64),('sf',128),('of',2048)):
            if name in condition:flag_reads|=mask
    # Zydis modified bits can be conditional(e.g.SHLC L with count0).
    # Only semantically unconditional writes can kill incoming conditions.
    flag_writes=FLAG_MASK if n in('add','sub','cmp','test')else FLAG_MASK&~1 if n in('inc','dec')else 0x801 if n=='imul'else 0
    return reads,writes,flag_reads,flag_writes
def frame_layout(function,loop,by,edges):
    members={i['at']for i in loop['instructions']};exit_at=loop['latch']+by[loop['latch']]['length']
    states={function['owner']:0};work=[function['owner']];read_bytes=set();written_bytes=set();returns=set()
    while work:
        at=work.pop();delta=states[at];i=by[at];n=i['name'];ops=visible(i)
        if at==loop['header']:
            targets={exit_at}
        else:
            require(at not in members,'unexpected entry to collapsed frame region')
            if n=='push':
                delta-=4;written_bytes.update(range(delta,delta+4))
            elif n=='pop':read_bytes.update(range(delta,delta+4));delta+=4
            elif n=='ret':
                adjustment=4+(ops[0]['value']if ops else 0);delta+=adjustment;returns.add(delta)
            else:
                if n!='lea':
                    for op in ops:
                        if op['kind']=='mem':
                            require(op['base']==4 and op['index']<0 and op['bits']==32,'non-frame control operand')
                            span=set(range(delta+op['disp'],delta+op['disp']+4))
                            if op['read']:read_bytes|=span
                            if op['write']:written_bytes|=span
                if ops and ops[0]['kind']=='reg'and ops[0]['reg']==4 and ops[0]['write']:
                    if n in('add','sub')and ops[1]['kind']=='imm':delta+=ops[1]['value']*(1 if n=='add'else-1)
                    elif n=='lea'and ops[1]['base']==4 and ops[1]['index']<0:delta+=ops[1]['disp']
                    else:raise Refusal('dynamic stack pointer in control')
            targets=edges[at]
        require(-8192<=delta<=8192,'control frame displacement budget')
        for to in targets:
            if to in states:require(states[to]==delta,'inconsistent control stack at CFG join')
            else:states[to]=delta;work.append(to)
    used=read_bytes|written_bytes;require(used and max(used)-min(used)<8192,'frame shadow budget')
    return {'begin':min(used),'end':max(used)+1,'read_bytes':sorted(read_bytes),
            'written_bytes':sorted(written_bytes),'return_sp_deltas':sorted(returns),
            'model':'Current translated ordinary-call RET adjustment;no dynamic return-target load. Capture/commit only a validated ordinary frame span;record dirty writes dynamically.'}
def analyze_control(function,loop):
    require(function.get('instruction_envelope_checked')in(True,1),'unchecked owner prefix/address-width metadata')
    require(not function['opaque_sites'],'opaque owner instruction')
    require(set(function['blocked_entries'])<={function['owner']},'foreign owner interior entry')
    require(1<=len(function['instructions'])<=4096,'owner instruction budget')
    plan=analyze_broadcast(loop);by,edges=graph(function)
    require(loop['owner']==function['owner'],'loop belongs to different owner')
    members={i['at']for i in loop['instructions']}
    require(all(by.get(i['at'])==i for i in loop['instructions']),'stale/mismatched loop decode')
    exit_at=by[loop['latch']]['at']+by[loop['latch']]['length']
    require(exit_at in by and exit_at not in members,'missing broadcast exit')
    for source,targets in edges.items():
        if source not in members:
            require(not((targets&members)-{loop['header']}),'owner jumps into broadcast interior')
        else:require(not(targets-members-{exit_at}),'unexpected broadcast exit')
    clobber_gpr=clobber_flags=0
    for at in members:
        r,w,fr,fw=effects(by[at]);clobber_gpr|=w;clobber_flags|=fw
    # Every possibly changed register/condition must be overwritten before it
    # is read on EVERY continuation path,including through another outer loop.
    work=[(exit_at,clobber_gpr,clobber_flags)];seen=set();kills=set()
    while work:
        at,gpr,flags=work.pop()
        if not(gpr or flags):continue
        require(at not in members,'changed loop state reaches another broadcast')
        state=(at,gpr,flags)
        if state in seen:continue
        seen.add(state);require(len(seen)<=8192,'continuation state budget')
        i=by[at];reads,writes,flag_reads,flag_writes=effects(i)
        require(not(reads&gpr),'broadcast GPR result read by continuation')
        require(not(flag_reads&flags),'broadcast flags read by continuation')
        if writes&gpr or flag_writes&flags:kills.add(at)
        gpr&=~writes;flags&=~flag_writes
        require(i['name']!='ret'or not(gpr or flags),'broadcast state observable at return')
        work.extend((to,gpr,flags)for to in edges[at])
    for at,i in by.items():
        if at in members:continue
        n=i['name'];ops=visible(i)
        require(n in OPERATIONS,'unsupported control operation')
        for op in i['operands'][i['visible']:]:
            if not(op['read']or op['write']):continue
            known=False
            if op['kind']=='reg':
                name=op.get('name')
                known=(name=='eflags'and n in(set(CONDITIONS)|{'add','sub','cmp','test','inc','dec','imul','shl'}))
                known|=(name=='eip'and op['bits']==32 and n in(set(CONDITIONS)|{'jmp','ret'}))
                known|=(op['reg']==4 and op['bits']==32 and n in('push','pop','ret'))
            elif op['kind']=='mem':
                known=n in('push','pop','ret')and op['bits']==32 and op['base']==4 and op['index']<0 and op['disp']==0 and op['segment']=='ss'
                known=known and bool(op['write'])==(n=='push')and bool(op['read'])==(n!='push')
            require(known,'unmodelled implicit control effect')
        if n!='lea':
            for op in ops:
                if op['kind']=='mem':
                    require(op['bits']==32 and op['base']==4 and op['index']<0 and op['segment']in('ss','ds'),'control accesses non-frame memory')
    frame=frame_layout(function,loop,by,edges)
    return {'owner':function['owner'],'header':loop['header'],'latch':loop['latch'],'exit':exit_at,'frame':frame,
            'broadcast':plan,'inner_gpr_clobber_mask':clobber_gpr,'inner_flags_clobber_mask':clobber_flags,
            'continuation_kill_sites':sorted(kills),'gpu_admitted':False,
            'requirements':['bounded original control-flow domain and complete transactional preflight before effects',
                            'call-private ordinary frame with no concurrent/escaped observations;valid ordinary data memory;frame disjoint from copy source/destinations;no-wrap/alignment bounds',
                            'ordered copy jobs;global immutable-source/disjoint-output proof before parallel GPU consumption',
                            'retain required CPU fields;canonical consumer/alias closure and native lifetime/publication remain separate',
                            'call flags returned separately;caller must honor original call/tail-call liveness policy']}

def lower_control(function,loop,function_name='copy_control'):
    require(re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]*',function_name or''),'C++ function identifier')
    plan=analyze_control(function,loop);by,edges=graph(function);members={i['at']for i in loop['instructions']}
    def reg(op):
        require(op['kind']=='reg'and 0<=op['reg']<8 and op['bits']in(8,16,32),'control GPR width')
        value='r['+str(op['reg'])+']'
        if op['bits']==32:return value
        shift=8 if op['name']in('ah','bh','ch','dh')else 0
        return'(('+value+('>>8u'if shift else'')+')&'+str((1<<op['bits'])-1)+'u)'
    def address(op):
        require(op['kind']=='mem'and op['segment']in('ds','ss'),'segmented control address')
        terms=[str(op['disp']&0xffffffff)+'u']
        for key,scale in(('base',1),('index',op['scale'])):
            if op[key]<0:continue
            require(0<=op[key]<8 and scale in(1,2,4,8),'control address scale')
            terms.append('r['+str(op[key])+']'+('*'+str(scale)+'u'if scale!=1 else''))
        return'uint32_t('+'+'.join(terms)+')'
    def read(op):
        if op['kind']=='reg':return reg(op)
        if op['kind']=='imm':return str(op['value']&0xffffffff)+'u'
        require(op['kind']=='mem'and op['bits']==32,'control scalar read')
        return'memory.Load32('+address(op)+')'
    def assign(op,value):
        if op['kind']=='reg':require(op['bits']==32,'partial control register write');return reg(op)+'='+value+';'
        require(op['kind']=='mem'and op['bits']==32,'control scalar write')
        return'memory.Store32('+address(op)+','+value+');'
    label=lambda at:'control_'+str(at)
    lines=['// Requires <array>,<atomic>,<cstdint>;no runtime/backend types.',
     'template<class Memory,class Copies> static std::array<uint32_t,5> '+function_name+'(std::array<uint32_t,8>&r,const std::array<uint32_t,5>&incoming,Memory&memory,Copies&copies){',
     'uint32_t cf=incoming[0],zf=incoming[1],sf=incoming[2],of=incoming[3],pf=incoming[4];',
     'const auto parity=[](uint32_t value){value^=value>>4u;return uint32_t((0x9669u>>(value&15u))&1u);};',
     'constexpr std::array<uint32_t,'+str(len(plan['broadcast']['field_offsets']))+'> fields={'+','.join(str(n)+'u'for n in plan['broadcast']['field_offsets'])+'};',
     'goto '+label(function['owner'])+';']
    for at in sorted(by):
        if at in members and at!=loop['header']:continue
        i=by[at];n=i['name'];ops=visible(i);code=[];following=at+i['length']
        lines.append(label(at)+':{')
        if at==loop['header']:
            b=plan['broadcast'];source='uint32_t(r['+str(b['source_register'])+']+'+str(b['source_origin_offset']&0xffffffff)+'u)'
            destination='uint32_t(r['+str(b['destination_register'])+']+'+str(b['destination_origin_offset']&0xffffffff)+'u)'
            code=['copies.Broadcast('+source+','+destination+',r['+str(b['counter_register'])+'],'+str(b['stride'])+'u,fields);','goto '+label(plan['exit'])+';']
        elif n=='mov':require(len(ops)==2,'control MOV operands');code=[assign(ops[0],read(ops[1]))]
        elif n=='lea':require(len(ops)==2,'control LEA operands');code=[assign(ops[0],address(ops[1]))]
        elif n=='push':
            require(len(ops)==1 and ops[0]['bits']==32,'control PUSH width')
            code=['uint32_t value='+read(ops[0])+';r[4]-=4u;memory.Store32(r[4],value);']
        elif n=='pop':
            require(len(ops)==1 and ops[0]['kind']=='reg'and ops[0]['bits']==32 and ops[0]['reg']!=4,'control POP destination')
            code=['uint32_t value=memory.Load32(r[4]);r[4]+=4u;',assign(ops[0],'value')]
        elif n=='ret':
            require(len(ops)<=1 and(not ops or ops[0]['kind']=='imm'),'control RET operands')
            adjustment=4+(ops[0]['value']if ops else 0)
            require(4<=adjustment<=65539,'control RET adjustment')
            code=['r[4]+='+str(adjustment)+'u;return {cf,zf,sf,of,pf};']
        elif n in('add','sub','inc','dec','cmp','test'):
            require(len(ops)==(1 if n in('inc','dec')else 2)and ops[0]['bits']==32,'control arithmetic operands')
            left=read(ops[0]);right='1u'if n in('inc','dec')else read(ops[1])
            symbol='+'if n in('add','inc')else'&'if n=='test'else'-'
            code=['uint32_t a='+left+',b='+right+',value=a'+symbol+'b;']
            if n not in('cmp','test'):code.append(assign(ops[0],'value'))
            if n in('add','sub','cmp'):
                code+=['cf='+('uint32_t(value<a)'if n=='add'else'uint32_t(a<b)')+';',
                       'of='+('((a^value)&(b^value))'if n=='add'else'((a^b)&(a^value))')+'>>31u;']
            elif n=='test':code+=['cf=0u;of=0u;']
            else:code+=['of=uint32_t('+('value==0x80000000u'if n=='inc'else'a==0x80000000u')+');']
            code+=['zf=uint32_t(value==0u);sf=value>>31u;pf=parity(value);']
        elif n=='shl':
            require(len(ops)==2 and ops[0]['kind']=='reg'and ops[0]['bits']==32,'control shift width')
            code=['uint32_t a='+read(ops[0])+',count=('+read(ops[1])+')&31u;',
                  'if(count){uint32_t value=a<<count;cf=(a>>(32u-count))&1u;of=(value>>31u)^cf;zf=uint32_t(value==0u);sf=value>>31u;pf=parity(value);'+assign(ops[0],'value')+'}']
        elif n=='imul':
            require(len(ops)==3 and ops[0]['kind']=='reg'and ops[0]['bits']==32 and all(op['bits']==32 or(op['kind']=='imm'and op['bits']in(8,16))for op in ops),'control IMUL operands')
            code=['int64_t product=int64_t(int32_t('+read(ops[1])+'))*int64_t(int32_t('+read(ops[2])+'));uint32_t value=uint32_t(product);cf=of=uint32_t(product!=int64_t(int32_t(value)));',assign(ops[0],'value')]
        elif n in CONDITIONS:
            barrier='std::atomic_signal_fence(std::memory_order_seq_cst);'if i['target']<=at else''
            code=['if('+CONDITIONS[n]+'){'+barrier+'goto '+label(i['target'])+';}']
        elif n=='jmp':code=['goto '+label(i['target'])+';']
        elif n=='nop':require(not ops,'operand-bearing control NOP')
        else:raise Refusal('unsupported emitted control operation '+n)
        if at!=loop['header']and n not in('ret','jmp'):code+=['goto '+label(following)+';']
        lines+=code+['}']
    lines+=['}']
    return '\n'.join(lines)+'\n',plan
