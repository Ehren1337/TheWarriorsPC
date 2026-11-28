"""Recover the bounded state setup before a recognized indexed stream call."""
from compiler.gpu_bank_binding import edges, reachable, returns
from compiler.gpu_leaf_effects import require, visible
from compiler.x86_stream_lifetime import _Routine, _mem, _reg


def recognize_indexed_prebind(bodies, renderer, stream_site, device, device_cell):
    by_owner={body['owner']:body for body in bodies}
    body=by_owner[renderer]
    require(not body['external_entries'] and not body['opaque_sites'],'alternate renderer entry')
    instructions,graph=edges(body)
    require(instructions[stream_site]['name']=='call','missing original stream call')
    used=reachable(graph,renderer,stream_site)
    calls=[i for i in body['instructions'] if i['at'] in used and i['name']=='call']
    require(len(calls)==4 and all(stream_site not in reachable(graph,renderer,i['at']) for i in calls),
            'unsupported prebind call paths')
    setup, deferred, push, push_again = [i['target'] for i in calls]
    require(push==push_again and len({setup,deferred,push})==3,'expected repeated original state push')
    eax,ecx,edx=map(_reg,('eax','ecx','edx'))

    p=_Routine(by_owner[push])
    cursor=p.absolute('mov',eax)
    p.step('add',eax,8)
    threshold=p.absolute('cmp',eax)
    p.branch('jnb',8)
    p.step('mov',_mem(-1,cursor),eax)
    p.step('mov',_mem(0,-8),ecx)
    p.step('mov',_mem(0,-4),edx)
    p.step('ret')
    p.step('push',edx)
    p.step('push',ecx)
    pointer=p.absolute('mov',ecx)
    reserve=p.call()
    p.step('pop',ecx)
    p.step('pop',edx)
    p.branch('jmp',0)
    p.done()
    require(cursor==device and pointer==device_cell and threshold==device+4 and
            reserve in by_owner and returns(by_owner[reserve])==0,
            'push producer differs from the verified device binding')

    d=_Routine(by_owner[deferred])
    mask,= [o['disp'] for o in visible(d.instructions[0]) if o['kind']=='mem']
    dirty,= [o['disp'] for o in visible(d.instructions[1]) if o['kind']=='mem']
    table,= [o['disp'] for o in visible(d.instructions[2]) if o['kind']=='mem']
    d.step('mov',eax,_mem(-1,mask,index=1,scale=4))
    d.step('or',_mem(-1,dirty),eax)
    d.step('mov',_mem(-1,table,index=1,scale=4),edx)
    d.step('ret')
    d.done()
    require(all(0<x<=0xfffffff0 and x%4==0 for x in (mask,dirty,table)) and
            len({mask,dirty,table,cursor,threshold,device_cell})==6,'aliased graphics metadata')

    # The exact caller sets the method and state index with unconditional
    # register definitions in a straight-line tail. Later callbacks remain
    # outside this leaf effects proof.
    def immediate_arg(call):
        off=body['instructions'].index(call)
        group=body['instructions'][off-3:off+1]
        require(all(graph[a['at']]=={b['at']} for a,b in zip(group,group[1:])),
                'nonlinear state argument tail')
        slot=group[1]
        ops=visible(slot)
        transfer=group[0]
        require(transfer['name']=='mov' and [o.get('name') for o in visible(transfer)]==['edx','ebx'],
                'different original state value')
        require(slot['name']=='mov' and len(ops)==2 and ops[0].get('name')=='ecx' and
                ops[1]['kind']=='imm','dynamic original state method or slot')
        return ops[1]['value']

    state,first,second=map(immediate_arg,calls[1:])
    begin=calls[0]['at']+calls[0]['length']
    value_load=instructions[begin]
    value_operands=visible(value_load)
    later=reachable(graph,begin,stream_site)
    require(value_load['name']=='mov' and len(value_operands)==2 and
            value_operands[0].get('name')=='ebx' and value_operands[1]['kind']=='imm' and
            all(not any(o.get('reg')==3 and o['write'] for o in instructions[at]['operands']) for at in later-{begin}),
            'state value changes before binding')
    require(0<=state<256 and all((head&0xfffc0003)==0x40000 and (head&0x1ffc) for head in (first,second)),
            'not two ordinary one-word state methods')
    return {'setup':setup,'deferred':deferred,'push':push,'reserve':reserve,'cursor':cursor,
            'threshold':threshold,'device_cell':device_cell,'mask_table':mask,'dirty':dirty,
            'state_table':table,'state':state,'value':value_operands[1]['value'],
            'methods':[first,second],'push_bytes':16,
            'requires_original_setup':True,'observer_closure':False}
