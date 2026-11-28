"""Recognize the original 3925 stream binding and reference update.

The signature is for a decoded library routine, rooted at the existing SDK
binding. It derives global addresses from operands, never from title addresses.
Original calls and memory effects remain mandatory. The plan describes a
conditional no-release path, not ownership or general observer closure.
"""
from compiler.gpu_bank_binding import edges, returns
from compiler.gpu_leaf_effects import require, visible


def _reg(name):
    return ('reg',name)


def _mem(base,offset,segment='ds',index=-1,scale=0):
    return ('mem',segment,base,index,scale,offset)


def _operand(op):
    if op['kind']=='reg':
        require(op['bits']==32,'partial register in stream binding')
        return _reg(op['name'])
    if op['kind']=='mem':
        require(op['bits']==32,'partial memory access in stream binding')
        return ('mem',op['segment'],op['base'],op['index'],op['scale'],op['disp'])
    require(op['kind']=='imm','unexpected stream operand')
    return op['value']


class _Routine:
    def __init__(self,body):
        self.instructions=body['instructions']
        self.addresses={i['at']:n for n,i in enumerate(self.instructions)}
        require(not body['external_entries'] and not body['opaque_sites'],'alternate or opaque stream entry')
        require(self.instructions[0]['at']==body['owner'],'stream body starts elsewhere')
        edges(body)
        self.pos=0

    def step(self,opcode,*operands):
        require(self.pos<len(self.instructions),'truncated stream routine')
        i=self.instructions[self.pos]
        self.pos+=1
        require(i['name']==opcode and tuple(map(_operand,visible(i)))==operands,
                'stream operation differs at '+str(self.pos))
        return i

    def absolute(self,opcode,dest):
        row=self.instructions[self.pos]
        args=visible(row)
        require(len(args)==2 and args[1]['kind']=='mem','missing stream global')
        offset=args[1]['disp']
        self.step(opcode,dest,_mem(-1,offset))
        require(0<offset<=0xfffffff0 and offset%4==0,'invalid stream global')
        return offset

    def branch(self,opcode,target):
        require(self.pos<len(self.instructions),'missing original stream branch')
        row=self.instructions[self.pos]
        args=visible(row)
        require(len(args)==1 and args[0]['kind']=='imm' and self.addresses.get(row['target'])==target and
                (row['at']+row['length']+args[0]['value'])&0xffffffff==row['target'],
                'stream branch target differs')
        self.step(opcode,args[0]['value'])

    def call(self):
        require(self.pos<len(self.instructions),'missing stream reference call')
        row=self.instructions[self.pos]
        args=visible(row)
        require(len(args)==1 and args[0]['kind']=='imm' and row['target'] and
                (row['at']+row['length']+args[0]['value'])&0xffffffff==row['target'],
                'unresolved stream reference call')
        self.step('call',args[0]['value'])
        return row['target']

    def done(self):
        require(self.pos==len(self.instructions),'extra stream instructions')


def recognize_stream_lifetime(bodies,binding):
    lookup={body['owner']:body for body in bodies}
    r=_Routine(lookup[binding])
    eax,ecx,edx,ebx,esi,edi=map(_reg,('eax','ecx','edx','ebx','esi','edi'))
    def stack(offset):
        return _mem(4,offset,'ss')

    r.step('push',ebx)
    r.step('mov',ebx,stack(12))
    r.step('test',ebx,ebx)
    r.step('push',esi)
    r.step('push',edi)
    device=r.absolute('mov',edi)
    r.branch('jz',9)
    r.step('push',ebx)
    addref=r.call()
    r.step('mov',eax,stack(16))
    r.step('lea',esi,_mem(0,0,index=0,scale=2))
    r.step('shl',esi,2)
    slot=visible(r.instructions[r.pos])[1]['disp']
    r.step('mov',eax,_mem(6,slot))
    r.step('test',eax,eax)
    r.branch('jz',26)
    r.step('mov',ecx,_mem(7,28))
    r.step('mov',_mem(0,8),ecx)
    r.step('mov',eax,_mem(6,slot))
    r.step('mov',edx,_mem(0,0))
    r.step('add',edx,-0x80000)
    r.step('mov',ecx,edx)
    r.step('test',ecx,0x78ffff)
    r.step('mov',_mem(0,0),edx)
    r.branch('jnz',26)
    r.step('push',eax)
    release=r.call()
    r.step('mov',ecx,_mem(6,slot-8))
    r.step('mov',eax,stack(24))
    r.step('cmp',eax,ecx)
    r.step('mov',ecx,_mem(7,8))
    r.branch('jnz',33)
    r.step('or',ecx,0x200)
    r.branch('jmp',34)
    r.step('or',ecx,0x280)
    r.step('mov',_mem(7,8),ecx)
    r.step('pop',edi)
    r.step('mov',_mem(6,slot),ebx)
    r.step('mov',_mem(6,slot-8),eax)
    r.step('pop',esi)
    r.step('pop',ebx)
    r.step('ret',12)
    r.done()
    require(slot>8 and slot%4==0 and slot+16*12<0xffffffff and device!=slot and device!=slot-8,
            'invalid stream table location')
    require(addref!=release and addref in lookup and release in lookup and returns(lookup[release])==4,
            'unqualified stream release ABI')

    a=_Routine(lookup[addref])
    a.step('push',esi)
    a.step('mov',esi,stack(8))
    a.step('mov',eax,_mem(6,0))
    a.step('mov',ecx,eax)
    a.step('and',ecx,0x70000)
    a.step('cmp',ecx,0x50000)
    a.branch('jnz',14)
    a.step('test',eax,0x780000)
    a.branch('jnz',14)
    a.step('mov',eax,_mem(6,20))
    a.step('test',eax,eax)
    a.branch('jz',14)
    a.step('push',eax)
    require(a.call()==addref,'parent AddRef no longer recursive')
    a.step('add',_mem(6,0),0x80000)
    a.step('pop',esi)
    a.step('ret',4)
    a.done()
    return {'binding':binding,'addref':addref,'release':release,'device':device,
            'resource_slot':slot,'stride_slot':slot-8,'slot_size':12,'dirty_offset':8,
            'device_stamp_offset':28,'resource_stamp_offset':8,'common_offset':0,'parent_offset':20,
            'ref_step':0x80000,'internal_mask':0x780000,'type_mask':0x70000,'recursive_type':0x50000,
            'release_mask':0x78ffff,'dirty_same':0x200,'dirty_changed':0x280}
