"""Recognize the reviewed indexed packer and lower its bounded CPU tail.

The signatures cover the complete decoded packer and its arithmetic helper,
including operands, flags and CFG. Relocation alone does not change a match.
Unknown implementations keep the original lowering. For a recognized body,
the normal weak targets also expose their original linked identity.
"""

from collections import Counter, defaultdict
from hashlib import sha256
import json
import re

from compiler.gpu_leaf_effects import Refusal, require
from compiler.x86_indexed_outer import analyze_indexed_outer, guard_indexed_outer
from compiler.x86_indexed_render import (
    analyze_indexed_render, guard_render_body, inspect_render_lowering,
)


# Normalized code signatures from the mapped continuation differential check.
_PACKER = '0f45d04feb6e202b28716c044b7031f3c922b5153663eed2b447f20fa90eb5a5'
_HELPER = '788ec3b7654970e940efb76ff2f7233ca65aa7cfb3e35e3f2aca102af62111d3'
_ROW_WORDS = ((0, 0), (4, 4), (8, 8), (24, 12), (28, 16), (32, 20), (36, 28),
              (40, 32), (72, 36), (52, 40), (68, 44), (64, 48))
_OPAQUE_LOWERING = re.compile(r'\b(?:x86_icall|x86_kernel|x86_resume|x86_trap|RunIndexedSourceCall|catch)\b')


def _normalized(body, helper=None):
    require(not any(body[key] for key in ('opaque_sites', 'external_entries', 'indirect_calls',
                                           'preserved_entries', 'fallthrough_splits', 'stack_only_calls')),
            'packer has opaque or separately linked effects')
    rows = sorted(body['instructions'], key=lambda item: item['at'])
    entry = body['owner']
    require(rows and rows[0]['at'] == entry and len(rows) <= 512, 'invalid packer body')
    addresses = {row['at'] for row in rows}
    require(len(addresses) == len(rows), 'duplicate packer instruction')
    uniforms = {}
    code = []
    for row in rows:
        at, target = row['at'], row['target']
        operands = [operand.copy() for operand in row['operands']]
        if target:
            require(operands and operands[0]['kind'] == 'imm' and
                    (at + row['length'] + operands[0]['value']) & 0xffffffff == target,
                    'nonrelative packer control transfer')
            if row['name'] == 'call':
                require(helper is not None and target == helper, 'unreviewed packer callee')
                operands[0]['value'] = 'helper'
                target = 'helper'
            else:
                require(target in addresses, 'unresolved packer branch')
                target -= entry
        for operand in operands:
            if operand['kind'] == 'mem' and operand['base'] == operand['index'] == -1:
                require(operand['segment'] == 'ds' and operand['read'] and not operand['write'] and
                        operand['bits'] == 32 and 0 < operand['disp'] <= 0xfffffffc,
                        'unreviewed absolute packer access')
                address = operand['disp']
                operand['disp'] = uniforms.setdefault(address, len(uniforms))
        code.append(row | {'at': at-entry, 'target': target, 'operands': operands})
    graph = sorted((a-entry, b-entry) for a, b in body['edges'])
    encoded = json.dumps((code, graph), sort_keys=True, separators=(',', ':')).encode('ascii')
    return sha256(encoded).hexdigest(), list(uniforms), [row['at'] for row in rows]


def recognize_indexed_packer_tail(candidate, bodies, submission=(0, 0, 0)):
    entry = candidate['packer']
    body = bodies[entry]
    bank = candidate['bank']
    shape = bank['packer_input']
    frame = candidate['ordinary_entry_frame']
    require(frame.get('packer_return') and shape['return_pop'] == 12 and
            (shape['source_row_stride'], shape['source_record_stride'], bank['stride']) == (76, 2524, 52),
            'unreviewed packer input layout')
    calls = {row['target'] for row in body['instructions'] if row['name'] == 'call'}
    require(len(calls) == 1 and calls <= bodies.keys(), 'unreviewed packer helper graph')
    helper, = calls
    digest, uniforms, instructions = _normalized(body, helper)
    child, child_uniforms, helper_instructions = _normalized(bodies[helper])
    require(digest == _PACKER and child == _HELPER and len(uniforms) == 3 and not child_uniforms,
            'unreviewed complete packer or helper shape')

    # The signatures bind the two loop entries, their local stack slots,
    # counters, strides, four-row recurrence and the complete retained tail.
    require(entry + 0x52 in instructions and entry + 0x73 in instructions,
            'missing reviewed packer loop entries')
    acquisition = {key: bank[key] for key in ('outer', 'acquire', 'acquire_site', 'producer_site',
                                               'resource_data_getter')}
    acquisition['packer_resume'] = frame['packer_return']['resume']
    acquisition['comments'] = {str(address): sorted(row['at'] for row in bodies[address]['instructions'])
                                for address in (bank['outer'], bank['acquire'], bank['resource_data_getter'])
                                if address in bodies}
    result = {'producer': candidate['producer'], 'site': bank['packer_site'], 'entry': entry, 'helper': helper,
            'outer': entry + 0x52, 'inner': entry + 0x73, 'instructions': instructions,
            'helper_instructions': helper_instructions,
            'row_stride': shape['source_row_stride'], 'record_stride': shape['source_record_stride'],
            'vertex_stride': bank['stride'], 'uniforms': uniforms,
            'effects': [12, 16, 20, 24, 28, 32, 36, 4096, 45059, 128],
            'coefficient': uniforms[0], 'acquisition': acquisition}
    try:
        result['outer_observers'] = analyze_indexed_outer(
            bodies[bank['outer']], bank['producer_site'], candidate['producer'],
            bank['render_site'], candidate['renderer'])
    except (Refusal, KeyError) as problem:
        result['outer_observer_refusal'] = str(problem) or 'incomplete indexed outer evidence'
    from compiler.x86_indexed_writer import recognize_indexed_writer
    try:
        result['writer'] = recognize_indexed_writer(candidate, bodies)
    except (Refusal, KeyError, StopIteration) as problem:
        result['writer_refusal'] = str(problem) or 'incomplete packet writer evidence'
    try:
        result['render_observers'] = analyze_indexed_render(candidate, bodies, result.get('writer'), submission)
    except (Refusal, KeyError) as problem:
        result['render_observer_refusal'] = str(problem) or 'incomplete indexed renderer evidence'
    return result


def _linked_body(partitions, entry, instructions, allow_unwind=False):
    name = f'sub_{entry:08X}'
    body_pattern = re.compile(rf'^X86_FUNC\(__imp__{name}\) \{{\n.*?^\}}', re.M | re.S)
    definition = re.compile(rf'^X86_\w*FUNC\({name}(?=[,)])[^\n]*$', re.M)
    bodies = [(owner, match.group()) for owner, text in partitions.items()
              for match in body_pattern.finditer(text)]
    wrappers = [(owner, match.group()) for owner, text in partitions.items()
                for match in definition.finditer(text)]
    require(len(bodies) == len(wrappers) == 1 and bodies[0][0] == wrappers[0][0],
            'missing or ambiguous packer or helper owner')
    owner, body = bodies[0]
    _, wrapper = wrappers[0]
    weak = f'X86_WEAK_FUNC({name}, __imp__{name})'
    original = f'X86_NATIVE_DEFAULT_FUNC({name}, __imp__{name})'
    require(wrapper in (weak, original), 'packer or helper wrapper has other effects')
    comments = [int(pc, 16) for pc in re.findall(r'^\t// ([A-F0-9]{8}) ', body, re.M)]
    require((instructions is None or comments == instructions) and (allow_unwind or not _OPAQUE_LOWERING.search(body)),
            'lowered packer or helper differs from its proof')
    return body, owner, wrapper, original


def _lower(body, tail, name):
    helper = f'sub_{tail["helper"]:08X}'
    calls = re.findall(r'\b(sub_[0-9A-F]+)\(ctx, base\)', body)
    require(calls and set(calls) == {helper}, 'lowered packer helper differs from its proof')
    body = re.sub(r'^X86_FUNC\(\w+\)', f'X86_FUNC({name})', body, count=1)
    transitions = (
        (tail['outer'], f'''    {{
        const uint32_t skipped = X86_MEM32(ctx.esp + 0x1cu) - 1u;
        X86_MEM32(ctx.esp + 0x10u) += skipped * {tail['record_stride']}u;
        X86_MEM32(ctx.esp + 0x1cu) = 1u;
        ctx.edi += skipped * ctx.edx * {tail['vertex_stride']}u;
    }}'''),
        (tail['inner'], f'''    {{
        const uint32_t skipped = (ctx.edx / 4u - 1u) * 4u;
        X86_MEM32(ctx.esp + 0x14u) = skipped;
        X86_MEM32(ctx.esp + 0x18u) = skipped + 3u;
        ctx.esi += skipped * {tail['row_stride']}u;
        ctx.edi += skipped * {tail['vertex_stride']}u;
        ctx.ebp += skipped * {tail['vertex_stride']}u;
    }}'''),
    )
    for pc, transition in transitions:
        label = f'loc_{pc:08X}:\n'
        require(body.count(label) == 1, 'missing unique lowered loop label')
        body = body.replace(label, label + transition + '\n', 1)
    return body


def _plain_call(site, entry, resume):
    return (f'\t// {site:08X} call 0x{entry:08X}\n'
            f'\tX86_PUSH32(0x{resume:X}u); sub_{entry:08X}(ctx, base);')


def _substitute_once(body, old, new):
    require(body.count(old) == 1, 'missing or ambiguous original indexed call lowering')
    return body.replace(old, new, 1)


def _wrap_acquisition(partitions, tail, suffix, guarded_renderer, observe_source):
    plan = tail['acquisition']
    acquire, getter, producer = plan['acquire'], plan['resource_data_getter'], tail['producer']
    comments = plan['comments']
    before = _linked_body(partitions, plan['outer'], comments[str(plan['outer'])])
    producer_def = _linked_body(partitions, producer, None, allow_unwind=True)
    callee = _linked_body(partitions, acquire, comments[str(acquire)])
    resource = _linked_body(partitions, getter, comments[str(getter)])
    outer, effect = before[0], producer_def[0]
    outer_accesses = 0
    refusal = tail.get('outer_observer_refusal') if observe_source else None
    if observe_source and (observations := tail.get('outer_observers')):
        try:
            outer = guard_indexed_outer(outer, observations, guarded_renderer)
        except (Refusal, KeyError) as error:
            refusal = str(error)
        else:
            outer_accesses = len(observations['accesses'])
    qualifier = 'temp_recomp::generated_indexed_tails::'
    guard = '#if TEMP_RECOMP_NATIVE_INDEXED_PACKER'
    first_line, _, rest = outer.partition('\n')
    new_outer = first_line + f'''
{guard}
    temp_recomp::IndexedPackerAcquisition indexed_acquired(ctx, base, *{qualifier}Recipe{suffix});
#endif
''' + rest
    call = _plain_call(plan['acquire_site'], acquire, plan['acquire_site'] + 5)
    new_outer = _substitute_once(new_outer, call, f'''{guard}
    indexed_acquired.BeforeAcquire({qualifier}OriginalAcquire{suffix}(), ctx.esi);
#endif
{call}
{guard}
    indexed_acquired.AfterAcquire(ctx.esi);
#endif''')
    call = _plain_call(plan['producer_site'], producer, plan['producer_site'] + 5)
    new_outer = _substitute_once(new_outer, call, f'''    {{
{guard}
        const auto indexed_producer = indexed_acquired.EnterProducer({qualifier}OriginalProducer{suffix}());
#endif
{call}
    }}''')
    site, entry = tail['site'], tail['entry']
    call = _plain_call(site, entry, plan['packer_resume'])
    comment, push = call.split('\n', 1)
    if observe_source:
        observed = f'\ttemp_recomp::RunIndexedSourceCall(ctx, 0x{site:X}u, 0x{entry:X}u, nullptr, [&] {{'
        call = comment + '\n' + observed + '\n' + push
        replacement = comment + '\n' + observed + f'''
{guard}
    if ({qualifier}TryPacker{suffix}(ctx, base)) return;
#endif
''' + push
    else:
        # The direct packer completes the call itself on success. In either
        # case, continue executing the original caller after the call site.
        replacement = f'''{comment}
{guard}
    if (!{qualifier}TryPacker{suffix}(ctx, base)) {{
#endif
{push}
{guard}
    }}
#endif'''
    new_effect = _substitute_once(effect, call, replacement)
    return (((before, new_outer), (producer_def, new_effect)), (callee, resource, producer_def),
            outer_accesses, refusal)


def _render_acquisition(header, source, tail, index, suffix, deferred_allowed):
    plan, site, entry = tail['acquisition'], tail['site'], tail['entry']
    header.extend((
        '#if TEMP_RECOMP_NATIVE_INDEXED_PACKER',
        f'inline constexpr const auto* Recipe{suffix} = [] {{',
        '    for (const auto& candidate : generated_indexed_packers::Recipes)',
        f'        if (candidate.call_site == {site}u && candidate.callee == {entry}u &&',
        f'            candidate.producer == {tail["producer"]}u) return &candidate;',
        '    return static_cast<const IndexedPackerBindingRecipe*>(nullptr);',
        '}();',
        f'static_assert(Recipe{suffix});',
        f'bool OriginalAcquire{suffix}() noexcept;',
        f'bool OriginalProducer{suffix}() noexcept;',
        f'bool TryPacker{suffix}(X86Context&, uint8_t*);',
        '#endif', '',
    ))
    source.append('#if TEMP_RECOMP_NATIVE_INDEXED_PACKER')
    for function, addresses in ((f'OriginalAcquire{suffix}', (plan['acquire'], plan['resource_data_getter'])),
                                (f'OriginalProducer{suffix}', (tail['producer'],))):
        names = [f'sub_{address:08X}' for address in addresses]
        source.extend(f'X86_EXTERN_FUNC(__native_default_{name});' for name in names)
        check = ' &&\n           '.join(
            f'x86_linked_function_equal(&::{name}, &__native_default_{name})' for name in names)
        source.extend((f'bool {function}() noexcept {{', f'    return {check};', '}'))
    source.extend((
        f'bool TryPacker{suffix}(X86Context& ctx, uint8_t* base) {{',
        f'    const auto& tail = Tails[{index}];',
        # Keep column and row admission inside the mapped replay envelope.
        f'    constexpr IndexedPackerInputBounds bounds{{256u, 33u, {256 * tail["record_stride"]}u}};',
        f'    const IndexedCanonicalPackerLayout layout{{*Recipe{suffix}, tail.effects, bounds, tail.rows,',
        '                                             tail.coefficient, tail.reduced, tail.original_links};',
        f'    return IndexedPackerAcquisition::TryPacker(ctx, base, layout, {str(deferred_allowed).lower()});',
        '}',
        '#endif', '',
    ))

def _wrap_writer(partitions, tail, suffix):
    plan = tail['writer']
    addresses = (plan['render'],plan['dispatch'],plan['writer'])
    renderer, dispatcher, writer = links = tuple(
        _linked_body(partitions,address,plan['instructions'][str(address)]) for address in addresses)
    outer = _linked_body(partitions,tail['acquisition']['outer'],None,allow_unwind=True)
    qualifier = 'temp_recomp::generated_indexed_tails::'
    register = lambda number: 'ctx.' + ('eax','ecx','edx','ebx','esp','ebp','esi','edi')[number]

    def scoped_call(body, site, target, statement):
        call = _plain_call(site,target,site+5)
        statement = statement.replace('\n','\n        ')
        return _substitute_once(body,call,f'''    {{
#if TEMP_RECOMP_NATIVE_INDEXED_PACKER
        {statement}
#endif
{call}
    }}''')

    root = scoped_call(outer[0],plan['render_site'],plan['render'],
        'temp_recomp::IndexedWriterCollection indexed_packets;\n'
        'const auto indexed_render = indexed_acquired.EnterWriterRender('
        'temp_recomp::IndexedWriterObservationScope::Current() && '
        f'{qualifier}OriginalWriterLinks{suffix}(), {register(plan["owner_register"])});')
    render = renderer[0]
    for site in plan['dispatch_sites']:
        render = scoped_call(render,site,plan['dispatch'],
            f'const temp_recomp::IndexedWriterDispatch indexed_dispatch(ctx, base, {register(plan["bank_register"])});')

    dispatch = dispatcher[0]
    for call in plan.get('register_calls', ()):
        site = call['site']
        dispatch = scoped_call(dispatch,site,plan['writer'],
            f'const temp_recomp::IndexedWriterCall indexed_call(ctx, base, {site + 5}u, {call["primitive"]}u, '
            f'{register(call["count_register"])}, {register(call["indices_register"])});')

    body, newline, rest = writer[0].partition('\n')
    body += newline + f'''#if TEMP_RECOMP_NATIVE_INDEXED_PACKER
    temp_recomp::IndexedWriterInvocation indexed_writer(ctx, base, {qualifier}WriterResumes{suffix});
#endif
''' + rest
    p = plan['publication']
    for site, statement in (
        (p['begin_next'],f'AfterBegin({register(p["begin_cursor"])})'),
        (p['reserve'],f'BeforeReserve({register(p["reserve_cursor"])})'),
        (p['reserve_next'],f'AfterReserve({register(p["reserve_result"])})'),
        (p['commit_next'],f'AfterCommit({register(p["end_cursor"])}, {register(p["device"])})'),
    ):
        marker = f'\t// {site:08X} '
        body = _substitute_once(body,marker,'#if TEMP_RECOMP_NATIVE_INDEXED_PACKER\n'
                                f'    indexed_writer.{statement};\n#endif\n'+marker)
    updates = [(outer,root),(renderer,render),(writer,body)]
    if dispatch != dispatcher[0]:
        updates.append((dispatcher,dispatch))
    return updates,links


def _render_writer(header, source, plan, suffix):
    resumes = ', '.join(f'{value}u' for value in plan['writer_resumes'])
    header.extend(('#if TEMP_RECOMP_NATIVE_INDEXED_PACKER',
        f'inline constexpr std::array WriterResumes{suffix}{{{resumes}}};',
        f'bool OriginalWriterLinks{suffix}() noexcept;', '#endif', ''))
    names = [f'sub_{plan[key]:08X}' for key in ('render','dispatch','writer')]
    source.append('#if TEMP_RECOMP_NATIVE_INDEXED_PACKER')
    source.extend(f'X86_EXTERN_FUNC(__native_default_{name});' for name in names)
    source.extend((f'bool OriginalWriterLinks{suffix}() noexcept {{',
        '    return ' + ' &&\n           '.join(
            f'x86_linked_function_equal(&::{name}, &__native_default_{name})' for name in names) + ';',
        '}', '#endif', ''))


def _guard_renderer(partitions, plan):
    owners = defaultdict(dict)
    pattern = re.compile(r'^X86_\w*FUNC\((?:__imp__)?sub_([A-F0-9]{8})(?=[,)])', re.M)
    for path, text in partitions.items():
        for address in {int(match[1], 16) for match in pattern.finditer(text)} & plan['bodies'].keys():
            owners[address][path] = text
    definitions = {}
    for owner, proof in plan['bodies'].items():
        try:
            definition = _linked_body(owners[owner], owner, proof['instructions'])
            inspect_render_lowering(definition[0], proof)
        except Refusal:
            continue
        definitions[owner] = definition
    require(plan['root'] in definitions and plan['setup'] in definitions,
            'renderer or setup lowering lacks a complete guard')

    reachable = {plan['root']}
    work = [plan['root']]
    while work:
        owner = work.pop()
        for _, callee in plan['bodies'][owner]['children']:
            if callee in definitions and callee not in reachable:
                reachable.add(callee)
                work.append(callee)
    guarded = {}
    for owner in sorted(reachable):
        original_body, file, weak, alias = definitions[owner]
        updated = guard_render_body(original_body, plan['bodies'][owner], reachable,
                                    plan['binding'], plan.get('fence'),
                                    plan.get('kick') if owner == plan.get('fence') else None)
        content = guarded.get(file, partitions[file])
        content = _substitute_once(content, original_body, updated)
        if weak != alias:
            content = re.sub(rf'^{re.escape(weak)}$', alias, content, count=1, flags=re.M)
        guarded[file] = content
    return guarded, reachable


def render_indexed_packer_tails(tails, partitions, *, observe_source=True):
    """Emit the guarded tail and qualify both original weak definitions together."""
    partitions = dict(partitions)
    header = ['#pragma once', '#include "cpu/x86_context.h"', '#include "indexed_packer_continuation.h"',
              '#include "indexed_packer_rows.h"',
              '#if TEMP_RECOMP_NATIVE_INDEXED_PACKER',
              '#include "indexed_packer_acquisition.h"', '#include "indexed_writer_collection.h"',
              '#include "indexed_packer_bindings.generated.h"',
              '#endif',
              '#include <array>', '', 'namespace temp_recomp::generated_indexed_tails {',
              'struct Tail {',
              '    uint32_t producer, site, entry, helper, coefficient;',
              '    IndexedPackerContinuationLayout effects;',
              '    IndexedPackerRows rows;', '    X86Func* reduced;',
              '    bool (*original_links)() noexcept;', '};', '']
    source = ['#include "x86_recomp_shared.h"', '#include "indexed_packer_tails.generated.h"',
              '', 'namespace temp_recomp::generated_indexed_tails {']
    descriptors = []
    refused = []
    linked_owners = set()
    live_owners = set()
    live_count = 0
    writer_count = 0
    outer_access_count = 0
    render_entries = set()
    stream_adapter = False
    fence_adapter = False
    occurrences = Counter(tail['entry'] for tail in tails)
    if tails:
        words = ', '.join('{%du, %du}' % word for word in _ROW_WORDS)
        header.append(f'inline constexpr std::array<IndexedPackerWord, {len(_ROW_WORDS)}> WordCopies{{{{{words}}}}};')
    for tail in tails:
        entry = tail['entry']
        helper = tail['helper']
        name = f'x86_reduced_indexed_packer_{entry:08X}'
        identity = f'x86_original_indexed_packer_{entry:08X}'
        suffix = f'{entry:08X}'
        try:
            require(occurrences[entry] == 1, 'ambiguous indexed packer entry')
            packer = _linked_body(partitions, entry, tail['instructions'])
            leaf = _linked_body(partitions, helper, tail['helper_instructions'])
            require(not re.search(r'\bsub_[0-9A-F]+\s*\(', leaf[0]),
                    'lowered helper has a direct call')
            body = _lower(packer[0], tail, name)
        except (Refusal, ValueError) as error:
            refused.append({'entry': entry, 'reason': str(error)})
            continue
        guarded_renderer = None
        plan = tail.get('render_observers') if observe_source else None
        render_refusal = tail.get('render_observer_refusal') if observe_source else None
        if plan:
            try:
                replacements, guarded = _guard_renderer(partitions, plan)
            except Refusal as error:
                render_refusal = str(error)
            else:
                partitions.update(replacements)
                live_owners.update(replacements)
                render_entries.update(guarded)
                stream_adapter |= plan['binding'] in guarded
                fence_adapter |= plan.get('fence') in guarded
                guarded_renderer = plan['root']
        if render_refusal:
            refused.append({'entry': entry, 'reason': render_refusal, 'stage': 'renderer setup'})
        try:
            acquisition, original_links, outer_accesses, outer_refusal = _wrap_acquisition(
                partitions, tail, suffix, guarded_renderer, observe_source)
        except (Refusal, ValueError, KeyError) as error:
            refused.append({'entry': entry, 'reason': str(error), 'stage': 'original acquisition'})
        else:
            for definition, update in acquisition:
                original_body, owner, _, _ = definition
                partitions[owner] = _substitute_once(partitions[owner], original_body, update)
                live_owners.add(owner)
            for _, owner, wrapper, alias in original_links:
                current = partitions[owner]
                if wrapper != alias:
                    partitions[owner] = re.sub(rf'^{re.escape(wrapper)}$', alias, current, count=1, flags=re.M)
                linked_owners.add(owner)
            live_count += 1
            outer_access_count += outer_accesses
            writer_proved = False
            if outer_refusal:
                refused.append({'entry': entry, 'reason': outer_refusal,
                                'stage': 'outer continuation'})
            if observe_source and 'writer' in tail:
                try:
                    writers, writer_links = _wrap_writer(partitions,tail,suffix)
                except (Refusal, ValueError, KeyError, IndexError) as error:
                    refused.append({'entry':entry,'reason':str(error),'stage':'original packet writer'})
                else:
                    for definition, update in writers:
                        original_body, owner, _, _ = definition
                        partitions[owner] = _substitute_once(partitions[owner],original_body,update)
                        live_owners.add(owner)
                    for _, owner, wrapper, alias in writer_links:
                        if wrapper != alias:
                            partitions[owner] = re.sub(rf'^{re.escape(wrapper)}$',alias,
                                                       partitions[owner],count=1,flags=re.M)
                        linked_owners.add(owner)
                    _render_writer(header,source,tail['writer'],suffix)
                    writer_count += 1
                    writer_proved = True
            deferred_allowed = bool(guarded_renderer and outer_accesses and not outer_refusal and writer_proved)
            _render_acquisition(header, source, tail, len(descriptors), suffix, deferred_allowed)
        for _, owner, wrapper, original in (packer, leaf):
            if wrapper != original:
                before = partitions[owner]
                partitions[owner] = re.sub(rf'^{re.escape(wrapper)}$', original, before, count=1, flags=re.M)
            linked_owners.add(owner)
        header.append(f'extern "C" void {name}(X86Context&, uint8_t*);')
        header.append(f'extern "C" bool {identity}() noexcept;')
        uniforms_name = f'Uniforms{len(descriptors)}'
        uniforms = ', '.join('{%du, 4u}' % address for address in tail['uniforms'])
        header.append(f'inline constexpr std::array<IndexedGuestRange, 3> {uniforms_name}{{{{{uniforms}}}}};')
        key = ', '.join(f'{tail[field]}u' for field in ('producer', 'site', 'entry', 'helper', 'coefficient'))
        effects = ', '.join(f'{value}u' for value in tail['effects'])
        source_stride, packed_stride = tail["row_stride"], tail["vertex_stride"]
        fixed_rows = f'FixedIndexedPackerRows<{source_stride}u, {packed_stride}u, 12u, 24u, WordCopies>'
        rows = f'{{{source_stride}u, {packed_stride}u, WordCopies, 12u, 24u, &{fixed_rows}}}'
        descriptors.append(f'    {{{key}, {{{effects}, {uniforms_name}}}, {rows}, &{name}, &{identity}}},')
        links = [f'sub_{address:08X}' for address in (entry, helper)]
        for link in links:
            source.append(f'X86_EXTERN_FUNC(__native_default_{link});')
        source.extend((f'extern "C" bool {identity}() noexcept {{',
                       '    return ' + ' &&\n           '.join(
                           f'x86_linked_function_equal(&::{link}, &__native_default_{link})' for link in links) + ';',
                       '}', ''))
        source.extend((body, ''))
    for owner in live_owners:
        partitions[owner] = ('#if TEMP_RECOMP_NATIVE_INDEXED_PACKER\n'
                             '#include "indexed_packer_tails.generated.h"\n#endif\n' + partitions[owner])
    linked_owners.update(live_owners)
    if render_entries:
        aliases = ['#if TEMP_RECOMP_NATIVE_INDEXED_PACKER', *(
            f'extern "C" void __native_default_sub_{entry:08X}(X86Context&, uint8_t*);'
            for entry in sorted(render_entries))]
        if stream_adapter:
            aliases.append('extern "C" void temp_recomp_observed_stream_3925(X86Context&, uint8_t*);')
        if fence_adapter:
            aliases.extend(('#define TEMP_RECOMP_OBSERVED_FENCE_3925 1',
                            'extern "C" void temp_recomp_observed_fence_3925(X86Context&, uint8_t*);',
                            'extern "C" void temp_recomp_observed_kick_3925(X86Context&, uint8_t*);'))
        aliases.extend(('#endif', ''))
        at = header.index('namespace temp_recomp::generated_indexed_tails {')
        header[at:at] = aliases
    header.extend((f'inline constexpr std::array<Tail, {len(descriptors)}> Tails{{{{',
                   *descriptors, '}};', '', '} // namespace temp_recomp::generated_indexed_tails', ''))
    source.extend(('} // namespace temp_recomp::generated_indexed_tails', ''))
    return ('\n'.join(header), '\n'.join(source), len(descriptors), refused,
            {owner: partitions[owner] for owner in sorted(linked_owners)}, live_count, writer_count,
            outer_access_count, len(render_entries))
