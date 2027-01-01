"""Check an exact Victoria 3 PE against the selected native sources, without executing it."""
import argparse
from pathlib import Path
import re

from ironpe import PE
from native_profile import verified_profile
from recovery_core import AnchorBroken, Recover

SRC = Path(__file__).resolve().parents[1] / 'native' / 'src'
DEFAULT_EXE = Path(r'C:\Program Files (x86)\Steam\steamapps\common\Victoria 3\binaries\victoria3.exe')


def check(condition, label):
    if not condition:
        raise ValueError(label)


def signatures(pe, offsets, sort, values):
    entries = re.findall(r'\{(kRva\w+),\s*\{([^}]+)\},\s*"[^"]+"\}', offsets)
    sorts = re.findall(r'\{(0x[\da-fA-F]+),\s*\{([^}]+)\}\}', sort)
    check(len(entries) == 25 and len(sorts) == 6, 'expected 25 native and 6 sort signatures')
    seen = set()
    for key, pattern in entries + sorts:
        native = key.startswith('k')
        rva = values[key] if native else int(key, 16)
        signature = bytes(int(b, 0) for b in pattern.split(','))
        check(rva not in seen and pe.is_function_start(rva), f'nonunique or invalid function {key}')
        check(len(signature) == (8 if native else 12) and pe.rd(rva, len(signature)) == signature,
              f'entry signature mismatch {key}')
        seen.add(rva)


def identities(pe, rec, values, current):
    types = {
        'InterfaceIdler': 'CInGameInterfaceIdler', 'InterfaceGfx': 'CIngameInterfaceIdlerGfx',
        'InterfaceHandler': 'CIngameInterfaceHandler', 'MarketPanel': 'CMarketPanel',
        'StatePanel': 'CStatesPanel', 'GuiMarket': 'CDataMarket', 'GuiGoods': 'CDataGoods',
        'Good': 'CGoods', 'ArrowType': 'CPdxArrowType', 'SupplyArrow': 'CSupplyRouteArrowObject',
    }
    for label, name in types.items():
        address = values['kRva' + label + 'Vtable']
        col = rec.rtti.cols.get(pe.u64(address - 8) - pe.base)
        check(col and col['name'] == f'.?AV{name}@@' and col['off'] == col['cdoff'] == 0
              and pe.in_text(pe.u64(address) - pe.base), f'invalid RTTI for {name}')
    if current:
        for index, case, table in [(0, 0x238e2e8, 0x487d690), (9, 0x238e9f2, values['kRvaMarketPanelVtable']),
                                   (14, 0x238ed82, values['kRvaStatePanelVtable'])]:
            check(pe.u32(0x2390d94 + index * 4) == case and pe.u64(table + 9 * 8) == pe.base + 0x23874a0,
                  f'panel dispatch and tab setter {index}')
        for table, slot, target in [(0x4806e78, 0, 0x1a3bb90), (0x4806e78, 2, 0x1a3bad0),
                                    (0x4853188, 2, 0x21205f0), (0x48b3020, 2, 0x236f190)]:
            check(pe.u64(table + 8 * slot) == pe.base + target, 'native balance callable slot')


def discover_arrow(rec, v):
    ctor, vt, _ = rec.arrow_object_ctor()
    check(ctor == rec.arrow_object_ctor_cross()[0] == v['kRvaArrowCtor'], 'independent arrow constructors')
    field, flags, zeroed = rec.ctor_field_offsets(ctor)
    check((field, flags) == (v['kOffType'], (v['kOffFlags'], 7)) and
          {v['kOffConstantBuffer'], v['kOffVertexBuffer'], v['kOffPath']} <= set(zeroed), 'constructor layout')
    slot = rec.constant_buffer_slot()[0]
    check(slot['vtable_rva'] == vt and slot['supply_vtable_rva'] == v['kRvaSupplyArrowVtable']
          and (slot['slot_count'], slot['slot_index']) == (16, 15), 'arrow constant slot')
    check(rec.get_arrow_type()[0] == v['kRvaGetArrowType'], 'type resolver')
    check(rec.arrow_object_set_path()[0] == v['kRvaSetPath'], 'path setter')
    ensure, offset, _ = rec.ensure_constant_buffer()
    check((ensure, offset) == (v['kRvaEnsureConstants'], v['kOffConstantBuffer']), 'constant buffer')
    check(rec.render_device(ensure)[0] == v['kRvaArrowGraphics'], 'graphics identity global')
    check(rec.new_delete_allocator()[0] == v['kRvaAllocator'], 'allocator identity')
    append, index, _ = rec.bucket_append(slot, field, 0x30)
    check((append, index) == (v['kRvaBucketAppend'], 14), 'bucket append slot')
    buckets = rec.render_bucket_list(append)[0]
    check(rec.render_pass(buckets)[0] == v['kRvaRenderPass'], 'render pass')


def body(pe, rva):
    # Normalize RIP-relative references using the full instruction length, including immediates.
    lines = []
    for ins in pe.insns(rva, detail=False):
        operands = re.sub(r'\[rip ([+-]) (0x[\da-f]+)\]',
                          lambda m: f'[{ins.address + ins.size + int(m[1] + m[2], 16) - pe.base:#x}]',
                          ins.op_str)
        lines.append(f'{ins.mnemonic} {operands}')
    return lines


def ordered(lines, *patterns):
    stream = iter(lines)
    for pattern in patterns:
        check(pattern in stream, f'missing or out of order: {pattern}')


def check_1153(pe, v):
    def code(key):
        return body(pe, v['kRva' + key])

    def call(key):
        return f"call {pe.base + v['kRva' + key]:#x}"

    ordered(body(pe, 0x854cb0), f"mov rcx, qword ptr [{v['kRvaInterfaceIdlerGlobal']:#x}]")
    ordered(body(pe, 0x97be70), f"mov rcx, qword ptr [{v['kRvaGuiMarketRegistry']:#x}]", 'jmp 0x1409a9f00')
    ordered(body(pe, 0x2066a90), f"lea rsi, [rdi + {v['kMarketSortOffset']:#x}]", 'lea rdx, [rdi + 0x88]')

    # The wrapper allocates a fresh object. The constructor puts this in the type callback list.
    ordered(code('CreateSupplyArrow'), 'mov rdi, rcx', f"mov ecx, {v['kObjectSize']:#x}", 'mov rbx, rax',
            'mov rdx, rdi', 'mov rcx, rax', call('ArrowCtor'), f"lea rax, [{v['kRvaSupplyArrowVtable']:#x}]",
            'mov qword ptr [rbx], rax', 'mov rax, rbx')
    ordered(code('ArrowCtor'), f"mov qword ptr [rcx + {v['kOffMatrix']:#x}], 0x3f800000",
            'lea rcx, [rdi + 0x38]', 'mov qword ptr [rsp + 0x38], rsi', 'call 0x143b207d0')
    ordered(body(pe, 0x3b207d0), 'mov rsi, rdx', 'lea rdx, [rax + rax*8]',
            'mov rax, qword ptr [rsi]', 'mov qword ptr [rcx + rdx*8], rax')
    ordered(code('GetArrowType'), 'cmp qword ptr [rdx + 0x18], 0xf', 'mov ebx, dword ptr [rdx + 0x10]',
            'call 0x143b0b130', 'movsxd r14, dword ptr [rbp + 0x3c]', 'add rbx, qword ptr [rbp + 0x30]')
    asset = v['kRvaArrowAssetMap']
    ordered(body(pe, 0x3b0b130), f'cmp byte ptr [{asset+0x50:#x}], 0', f'lea rax, [{asset:#x}]')

    # SetPath keeps the path pointer. RenderPass reads it later through another callback.
    ordered(code('SetPath'), 'mov r15, rcx', f"mov qword ptr [rcx + {v['kOffPath']:#x}], rdx",
            'call qword ptr [0x5c70e40]', call('OffsetPathPoints'), 'mov rdx, rbx', 'mov rcx, r15',
            call('BuildVertexBuffer'))
    ordered(code('BuildVertexBuffer'), f"mov dword ptr [rsi + {v['kOffTotalLength']:#x}], eax",
            f"mov qword ptr [rsi + {v['kOffVertexBuffer']:#x}], rax")
    ordered(code('EnsureConstants'), 'mov rdi, rcx', 'call qword ptr [rax + 0x40]',
            f"mov qword ptr [rdi + {v['kOffConstantBuffer']:#x}], rax")
    ordered(code('RenderPass'), 'mov rbp, qword ptr [rdi + 0x68]', 'mov rcx, qword ptr [rdi + 0x70]',
            'call qword ptr [0x5c70e50]', 'mov r8, qword ptr [rdi + 0x60]', 'call qword ptr [rax + 0x78]')
    for fn, reg1, reg2 in [(0x298faa0, 'r14', 'r15'), (0x28bd190, 'rbp', 'r14')]:
        ordered(body(pe, fn), f'lea {reg1}, [0x2838e60]', f'lea {reg2}, [0x2838e80]',
                f'mov qword ptr [0x5c70e40], {reg1}', f'mov qword ptr [0x5c70e50], {reg2}')
    ordered(body(pe, 0x2838e60), 'lea rdx, [rcx + 0x10]', 'mov rcx, rax')
    ordered(body(pe, 0x2838e80), 'mov eax, dword ptr [rcx + 4]', 'mov eax, dword ptr [rcx]',
            'mov eax, dword ptr [rcx + 8]')
    ordered(code('BucketAppend'), 'mov rbx, rcx', 'mov qword ptr [rax + rcx*8], rbx')
    callers = pe.xref_funcs(v['kRvaBucketAppend'])
    check(len(callers) == 2, 'expected two native arrow submission routines')
    for caller in callers:
        ordered(body(pe, caller), f"mov rax, qword ptr [{v['kRvaArrowSubmitDomain']:#x}]",
                f"mov rax, qword ptr [{v['kRvaArrowSubmitStage']:#x}]", call('BucketAppend'))

    # MountData uses both mount sites before the roots refresh. GUI enumeration passes two string views.
    ordered(code('MountData'), 'mov rbx, r8', 'mov r12, rdx', 'mov r13, rcx',
            'xor r8d, r8d', call('MountAssetPath'), 'test eax, eax',
            'xor r8d, r8d', call('MountAssetPath'), 'test eax, eax', call('RefreshAssetRoots'))
    ordered(code('MountAssetPath'), 'mov rsi, rdx', 'test rdx, rdx', 'test r8, r8', 'cmovne r15, r8',
            'call 0x143e43b90', 'lea rcx, [0x4b2f558]', 'mov eax, 1')
    check(pe.cstr_at(0x4b2f558) == '_FrozenConfig.load() == false', 'VFS freeze precondition')
    ordered(code('RefreshAssetRoots'), 'call 0x143e43b90', 'mov rsi, qword ptr [rax + 0x28]')
    check(pe.cstr_at(0x4ad9dfc) == '.gui' and pe.cstr_at(0x4885b40) == 'gui', 'GUI root and suffix')
    ordered(body(pe, 0x379e770), 'lea rax, [0x4ad9dfc]', 'mov dword ptr [rsp + 0x48], 4',
            'lea rax, [0x4885b40]', 'mov dword ptr [rsp + 0x38], 3', 'mov r9d, 0xffffffff',
            'lea r8, [rsp + 0x50]', 'lea rdx, [rsp + 0x40]', 'lea rcx, [rsp + 0x30]', call('PreEnumerateAssets'))
    ordered(code('PreEnumerateAssets'), 'mov r14d, r9d', 'mov rdi, r8', 'mov rbx, rdx', 'mov rsi, rcx')

    # Verified 3-state multiplayer role byte (0=SP, 1=Client, 2=Host) read by ValidateEconomySession.
    mp_role = v['kRvaMpRole']
    role_in_data = any(name == '.data' and va <= mp_role and mp_role + 1 <= va + vsize
                       for name, va, vsize, _raw, _rsize in pe.secs)
    check(not pe.in_text(mp_role) and role_in_data, 'mp_role global outside writable .data section')
    ordered(body(pe, 0x0F9ECF0), f'movzx eax, byte ptr [{mp_role:#x}]', 'test al, 0xfd',
            'cmp byte ptr [0x5c9d6db], 0', 'cmp al, 2')

    # GameIsMultiplayer tests the entire DWORD global used by ValidateEconomySession.
    mp_global = v['kRvaGameIsMultiplayer']
    in_data = any(name == '.data' and va <= mp_global and mp_global + 4 <= va + vsize
                  for name, va, vsize, _raw, _rsize in pe.secs)
    check(not pe.in_text(mp_global) and in_data, 'GameIsMultiplayer global outside writable .data section')
    mp_body = [line.strip() for line in body(pe, 0x2038B70)[:3]]
    check(mp_body == [f'cmp dword ptr [{mp_global:#x}], 0', 'setne al', 'ret'],
          f'GameIsMultiplayer DWORD check mismatch: {mp_body}')


def verify(exe, version):
    pe = PE(exe)
    sha, offsets = verified_profile(pe.data, version)
    current = version == '1.15.3'
    check(re.findall(r'kNativeProfileComplete\s*=\s*(\w+)', offsets) == ['true'], 'native profile gate')

    def source(name):
        return re.sub(r'ProfileValue\((0x[\da-fA-F]+),\s*(0x[\da-fA-F]+)\)',
                      lambda m: m[2 if current else 1], (SRC / name).read_text('utf-8'))

    sort = source('native_logistics_sort.cpp')
    layout = offsets + source('state_panel.h') + source('arrow_lease.h') + sort
    values = {k: int(s, 16) for k, s in re.findall(r'constexpr (?:uint32_t|auto) (\w+)\s*=\s*(0x[\da-fA-F]+)', layout)}
    signatures(pe, offsets, sort, values)
    rec = Recover(pe)
    identities(pe, rec, values, current)
    discover_arrow(rec, values)
    if current:
        check_1153(pe, values)
        print('PASS 1.15.3 panel dispatch, balance callables, arrow ownership, VFS call sites, mp_role BYTE and GameIsMultiplayer DWORD')
    print(f'PASS {version} sha256={sha} complete=true signatures=25+6 RTTI=10 arrow discovery')
    print('OUTSIDE THIS STATIC CHECK: VFS timing and archive visibility, UI rows, simulation access, graphics device, '
          'path lifetime, rendering and world replacement')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--exe', type=Path, default=DEFAULT_EXE)
    parser.add_argument('--profile', choices=('1.15.1', '1.15.3'), default='1.15.3')
    args = parser.parse_args()
    try:
        verify(args.exe, args.profile)
    except (AnchorBroken, OSError, ValueError, KeyError, TypeError, RuntimeError) as exc:
        raise SystemExit(f'FAIL native profile {args.profile}: {exc}')
