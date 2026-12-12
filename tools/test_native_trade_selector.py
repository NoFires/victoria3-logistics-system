"""Exercise exact-build native selection bytes in an isolated synthetic world.

Does not load/launch/attach to Victoria 3. The current route getter, cost and seeded-choice functions
and valid-handle lookup execute unchanged. Province/owner services use explicit
fixture stubs; this does not prove a game access lease. Other unrelated reserved pages stay absent.
"""
import argparse
import ctypes as c
from native_profile import verified_profile
from pathlib import Path
import struct


def run(exe, version='1.15.1'):
    data = exe.read_bytes()
    expected, profile = verified_profile(data, version)
    updated = version == '1.15.3'
    getter = 0xd1b040 if updated else 0xd0f140
    assert f'0x{getter:08X}' in profile
    pe = struct.unpack_from('<I', data, 0x3c)[0]
    machine, sections = struct.unpack_from('<HH', data, pe + 4)
    optional_size = struct.unpack_from('<H', data, pe + 20)[0]
    assert machine == 0x8664
    table = pe + 24 + optional_size

    def code(rva, size):
        for i in range(sections):
            at = table + i * 40
            va, raw_size, raw = struct.unpack_from('<III', data, at + 12)
            if va <= rva and rva + size <= va + raw_size:
                return data[raw + rva - va:raw + rva - va + size]
        raise AssertionError('native code outside file sections')

    kernel = c.WinDLL('kernel32', use_last_error=True)
    kernel.VirtualAlloc.argtypes = [c.c_void_p, c.c_size_t, c.c_uint32, c.c_uint32]
    kernel.VirtualAlloc.restype = c.c_void_p
    kernel.VirtualProtect.argtypes = [c.c_void_p, c.c_size_t, c.c_uint32, c.POINTER(c.c_uint32)]
    kernel.VirtualProtect.restype = c.c_int
    kernel.VirtualFree.argtypes = [c.c_void_p, c.c_size_t, c.c_uint32]
    kernel.FlushInstructionCache.argtypes = [c.c_void_p, c.c_void_p, c.c_size_t]
    kernel.GetCurrentProcess.restype = c.c_void_p
    base = kernel.VirtualAlloc(None, 0x6000000, 0x2000, 1)
    assert base, 'reserve native address range'

    def commit(rva, size):
        assert kernel.VirtualAlloc(base + rva, size, 0x1000, 4) == base + rva

    def put(address, fmt, *values):
        raw = struct.pack('<' + fmt, *values)
        c.memmove(address, raw, len(raw))

    try:
        # 1.15.3 adds a country argument, owner-specific cached routes and toll exemptions.
        # The original cost, cached selection and tariff code run against synthetic country objects.
        if updated:
            functions = [(0xb189d0, 0xb2), (0xd11c30, 0x948), (getter, 0x580),
                         (0xf3e090, 0x232), (0x735ba0, 0xb2), (0x683330, 3)]
            services = [(0xc965e0, '4889c8c3'),            # province token
                        (0xf3c090, '0fb70289014889c8c3'),  # distinct owners
                        (0xf3c440, '8b41183b42180f94c0c3')]  # exempt same owner
            strait_slot = 0x5cac3d0
            jitter_slot = 0x5c41028
            constants = {0x5c41030: 100000000, 0x5c41008: 25000, 0x5c41038: 5000,
                         jitter_slot: 0, 0x5c454f0: 0, 0x5c454e0: 5000,
                         0x5c454d0: 10000, 0x5c454c8: 20000}
        else:
            functions = [(0xb0cf60, 0xb2), (0xd06a90, 0x8fb), (getter, 0x2a8)]
            services = [(0xc8b140, '4889c8c3'), (0xf2b2e0, 'c701000000004889c8c3')]
            strait_slot = 0x5c7a300
            jitter_slot = 0x5c0f1b8
            constants = {0x5c0f1c0: 100000000, 0x5c0f198: 25000, 0x5c0f1c8: 5000,
                         jitter_slot: 0, 0x5c13348: 0, 0x5c13328: 5000,
                         0x5c13310: 10000, 0x5c13308: 20000}
        blocks = [(address, code(address, size)) for address, size in functions]
        blocks.extend((address, bytes.fromhex(raw)) for address, raw in services)
        pages = {page for start, raw in blocks
                 for page in range(start & ~4095, start + len(raw), 4096)}
        for page in pages:
            commit(page, 4096)
        for address, raw in blocks:
            c.memmove(base + address, raw, len(raw))
        for page in pages:
            previous = c.c_uint32()
            assert kernel.VirtualProtect(base + page, 4096, 0x20, c.byref(previous))
            assert kernel.FlushInstructionCache(kernel.GetCurrentProcess(), base + page, 4096)
        for page in {address & ~4095 for address in [*constants, strait_slot]}:
            commit(page, 4096)
        countries = []
        if updated:
            commit(0x5c3e000, 4096)
            directory = c.create_string_buffer(0x40)
            records = c.create_string_buffer(48)
            vtable = (c.c_uint64 * 2)(0, base + 0x683330)
            countries = [c.create_string_buffer(0x30) for _ in range(3)]
            put(base + 0x5c3e220, 'Q', c.addressof(directory))
            put(c.addressof(directory) + 0x20, 'QII', c.addressof(records), 3, 3)
            for index, country in enumerate(countries):
                put(c.addressof(records) + index * 16 + 8, 'Q', c.addressof(country))
                put(c.addressof(country) + 0x10, 'QI', c.addressof(vtable), index)
        for rva, value in constants.items():
            put(base + rva, 'q', value)
        database = c.create_string_buffer(0x40)
        entries = c.create_string_buffer(32)
        objects = [c.create_string_buffer(0x130) for _ in range(2)]
        put(base + strait_slot, 'Q', c.addressof(database))
        put(c.addressof(database) + 0x20, 'Q', c.addressof(entries))
        put(c.addressof(database) + 0x2c, 'I', 2)
        ids = [0, 0x7f000001]
        for i, obj in enumerate(objects):
            put(c.addressof(entries) + i * 16 + 8, 'Q', c.addressof(obj))
            put(c.addressof(obj) + 8, 'I', ids[i])
            put(c.addressof(entries) + i * 16 + 4, 'I', ids[i] & 0xff000000)
        definitions = [c.create_string_buffer(0x60) for _ in objects]
        for obj, definition in zip(objects, definitions):
            put(c.addressof(obj) + 0x120, 'Q', c.addressof(definition))
            put(c.addressof(definition) + 0x40, 'HH', 1, 2)
        extra = [c.c_void_p] if updated else []
        select = c.WINFUNCTYPE(c.c_void_p, c.c_void_p, c.c_uint32, c.c_uint32, *extra)(base + getter)

        def hash_id(value):
            result = 0x811c9dc5
            for byte in struct.pack('<I', value):
                result = ((result ^ byte) * 0x1000193) & 0xffffffff
            return result

        cases = 0

        def exercise(distances, passages, modes, expected_index, endpoints=(0, 0xab000801), jitter=0, trader=0, cached=None):
            nonlocal cases
            paths = c.create_string_buffer(len(distances) * 0x38)
            vector = c.create_string_buffer(0x18)
            put(base + jitter_slot, 'q', jitter)
            market = c.create_string_buffer(0x320)
            groups = c.create_string_buffer(4 * 0x18)
            group = c.create_string_buffer(0x70 if updated else 0x48)
            destinations = c.create_string_buffer(4 * 0x28)
            source, destination = endpoints
            put(c.addressof(market) + 0x300, 'Q', c.addressof(groups))
            put(c.addressof(market) + 0x30c, 'I', 1)
            at = c.addressof(groups) + (hash_id(source) & 1) * 0x18
            put(at + 4, 'B', 1)
            put(at + 8, 'I', source)
            put(at + 0x10, 'Q', c.addressof(group))
            put(c.addressof(group) + 0x28, 'Q', c.addressof(destinations))
            put(c.addressof(group) + 0x34, 'I', 1)
            at = c.addressof(destinations) + (hash_id(destination) & 1) * 0x28
            put(at + 4, 'B', 1)
            put(at + 8, 'I', destination)
            lists = []
            for obj, tariff in zip(objects, modes):
                put(c.addressof(obj) + 0x12c, 'BB', *tariff)
            for i, (distance, route) in enumerate(zip(distances, passages)):
                item = c.addressof(paths) + i * 0x38
                put(item + 0x30, 'q', distance)
                if route:
                    handles = (c.c_uint32 * len(route))(*(ids[n] for n in route))
                    lists.append(handles)
                    put(item + 0x18, 'QII', c.addressof(handles), len(route), len(route))
            put(c.addressof(vector), 'QII', c.addressof(paths), len(distances), len(distances))
            put(at + 0x10, 'QII', c.addressof(paths), len(distances), len(distances))
            watched = [database, entries, *objects, *definitions, market, groups, group, destinations, paths, vector, *lists]
            args = []
            if updated:
                args.append(c.addressof(countries[trader]))
                cache = c.create_string_buffer(4 * 0x28)
                put(c.addressof(group) + 0x50, 'Q', c.addressof(cache))
                put(c.addressof(group) + 0x5c, 'I', 1)
                watched.extend([directory, records, vtable, *countries, cache])
                if cached is not None:
                    value = c.create_string_buffer(16)
                    put(c.addressof(value), 'II', *cached)
                    row = c.addressof(cache) + (hash_id(destination) & 1) * 0x28
                    put(row + 4, 'B', 1)
                    put(row + 8, 'I', destination)
                    put(row + 0x10, 'QII', c.addressof(value), 1, 1)
                    watched.append(value)
            before = [bytes(value) for value in watched]
            constant_before = [c.string_at(base + rva, 8) for rva in constants]
            chosen = select(c.addressof(market), source, destination, *args)
            assert chosen == c.addressof(paths) + expected_index * 0x38, (distances, passages, modes, expected_index)
            assert [bytes(value) for value in watched] == before, 'selector modified borrowed input'
            assert [c.string_at(base + rva, 8) for rva in constants] == constant_before, 'selector modified costs'
            cases += 1

        # Direct return, last/first winners and native stable tie order.
        exercise([100000000], [[1]], [(3, 3), (3, 3)], 0)
        exercise([400000000, 100000000, 200000000], [[], [], []], [(0, 0), (0, 0)], 1)
        exercise([100000000, 100000000, 100000000], [[], [], []], [(0, 0), (0, 0)], 0)
        # Sweep both directions of both straits. Uses original instructions,
        # with an independent small-integer oracle only for these test inputs.
        tariffs = [0, 5000, 10000, 20000]
        for a in range(4):
            for b in range(4):
                modes = [(a, b), (b, a)]
                costs = [100000 + (tariffs[a] + tariffs[b]) * 5,
                         175000, 125000 + (tariffs[a] + tariffs[b]) * 5]
                expected_index = min(range(3), key=lambda i: costs[i])
                exercise([100000000, 400000000, 200000000], [[0], [], [1]], modes, expected_index)
        # Changing the same current strait can reverse the selected native path.
        exercise([100000000, 400000000], [[1], []], [(0, 0), (0, 0)], 0)
        exercise([100000000, 400000000], [[1], []], [(0, 0), (3, 3)], 1)
        if updated:
            # Only the first shore charges a toll. Trader 1 is exempt, trader 2 still pays.
            exercise([100000000, 400000000], [[1], []], [(0, 0), (3, 0)], 1, trader=2)
            exercise([100000000, 400000000], [[1], []], [(0, 0), (3, 0)], 0, trader=1)
            for trader, choice, expected_index in [(0, 1, 1), (1, 1, 0), (0, 2, 0)]:
                exercise([100000000, 400000000], [[], []], [(0, 0)] * 2, expected_index,
                         trader=trader, cached=(0, choice))
        # Independent oracle for the newly added endpoint-seeded tie jitter.
        for source, destination in [(0, 1), (0xab000801, 0x12000002), (1, 0)]:
            a, b = hash_id(source), hash_id(destination)
            seed = a ^ ((b + 0x9e3779b9 + (a << 6) + (a >> 2)) & 0xffffffff)
            routes = [[0], [1], []]
            factors = []
            for route in routes:
                value = seed
                for index in route:
                    a, b = hash_id(value), hash_id(ids[index])
                    value = a ^ ((b + 0x9e3779b9 + (a << 6) + (a >> 2)) & 0xffffffff)
                factors.append(100000 + (value % 1001) * 200 - 100000)
            exercise([100000000] * 3, routes, [(0, 0)] * 2,
                     min(range(3), key=lambda i: factors[i]), (source, destination), 100000)
        print(f'PASS: native selector ABI, {cases} cases, current tariffs, full endpoint handles, seeded choice and read-only inputs (province/owner fixture services); sha256={expected}')
    finally:
        kernel.VirtualFree(base, 0, 0x8000)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--exe', type=Path, default=Path(r'C:\Program Files (x86)\Steam\steamapps\common\Victoria 3\binaries\victoria3.exe'))
    parser.add_argument('--profile', choices=('1.15.1', '1.15.3'), default='1.15.3')
    args = parser.parse_args()
    run(args.exe, args.profile)
