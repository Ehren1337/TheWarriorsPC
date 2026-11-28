"""Connect a decoded committed writer to its already recognized producer."""

from compiler.gpu_leaf_effects import require


def writer_register_calls(dispatcher, writer):
    """Recognize original arguments whose registers survive the three pushes."""
    incoming = {}
    for source, target in dispatcher['edges']:
        incoming.setdefault(target, set()).add(source)
    code = dispatcher['instructions']
    result = []
    for index, call in enumerate(code):
        if index < 3 or call['name'] != 'call' or call['target'] != writer or call['length'] != 5:
            continue
        pushes = code[index-3:index]
        if any(push['name'] != 'push' or push['visible'] != 1 or push['stack_width'] != 32
               for push in pushes) or call['stack_width'] != 32:
            continue
        if any(left['at'] + left['length'] != right['at'] or incoming.get(right['at']) != {left['at']}
               for left, right in zip(pushes, (*pushes[1:], call))):
            continue
        indices, count, primitive = (push['operands'][0] for push in pushes)
        if any(arg['kind'] != 'reg' or arg['bits'] != 32 or arg['reg'] not in (0, 1, 2, 3, 5, 6, 7)
               for arg in (indices, count)):
            continue
        if primitive['kind'] != 'imm' or not 1 <= primitive['value'] <= 10:
            continue
        result.append({'site': call['at'], 'primitive': primitive['value'],
                       'count_register': count['reg'], 'indices_register': indices['reg']})
    return result


def recognize_indexed_writer(candidate, bodies):
    render = candidate['renderer']
    bank = candidate['bank']
    outer = bodies[bank['outer']]['instructions']
    caller = next(i for i, row in enumerate(outer) if row['at'] == bank['render_site'])
    require(caller != 0, 'missing original render owner input')
    owner = outer[caller-1]
    require(owner['name'] == 'mov' and owner['at']+owner['length'] == bank['render_site'],
            'render owner input is not a direct load')
    output, address = owner['operands'][:2]
    require(output['kind'] == 'reg' and output['bits'] == 32 and address['kind'] == 'mem' and
            address['index'] == -1 and address['base'] >= 0 and address['disp'] == bank['owner_offset'],
            'render owner input does not match the acquired object')
    dispatches = {}
    for row in bodies[render]['instructions']:
        child = bodies.get(row['target'])
        if row['name'] != 'call' or row['at'] <= bank['stream_site'] or not child:
            continue
        children = {call['target'] for call in child['instructions'] if call['name'] == 'call' and
                    bodies.get(call['target'], {}).get('packet_writer')}
        if children:
            require(len(children) == 1, 'ambiguous writer call path')
            dispatches.setdefault((row['target'], children.pop()), []).append(row['at'])
    require(len(dispatches) == 1, 'no unique committed packet writer')
    (dispatch, writer), sites = next(iter(dispatches.items()))
    dispatcher = bodies[dispatch]
    require(not any(dispatcher[key] for key in ('opaque_sites','external_entries','preserved_entries')),
            'unproved dispatcher entry')
    # Check the initial non-stack memory read that consumes the bank record.
    stream = next(operand for row in dispatcher['instructions']
                  for operand in row['operands'][:row['visible']] if operand['kind'] == 'mem' and
                  operand['read'] and operand['segment'] == 'ds' and operand['base'] not in (-1, 4, 5))
    require(stream['index'] == -1 and stream['bits'] == 32,
            'unproved dispatcher record input')
    resumes = [row['at']+row['length'] for row in dispatcher['instructions']
               if row['name'] == 'call' and row['target'] == writer]
    require(resumes and len(resumes) <= 16 and len(sites) <= 16, 'unbounded writer invocation')
    return {
        'render':render, 'render_site':bank['render_site'], 'owner_register':output['reg'],
        'dispatch':dispatch, 'dispatch_sites':sites, 'bank_register':stream['base'], 'writer':writer,
        'writer_resumes':resumes, 'register_calls':writer_register_calls(dispatcher, writer), 'instructions':{
            str(address):[row['at'] for row in bodies[address]['instructions']]
            for address in (render,dispatch,writer)},
        'publication':bodies[writer]['packet_writer']
    }
