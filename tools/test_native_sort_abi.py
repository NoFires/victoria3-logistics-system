"""Execute current native comparator/registration/sort bytes outside the game.

Allocation, map insertion, hashing and numeric getters are explicit fixtures;
this verifies ABI/ownership and native ordering, not a live GUI access window.
"""
import argparse
import ctypes as c
from native_profile import verified_profile
from pathlib import Path
import struct
from ironpe import PE


def run(exe, version='1.15.1'):
    pe = PE(exe)
    verified_profile(pe.data, version)
    def entry(old, new):
        return new if version == '1.15.3' else old
    kernel = c.WinDLL('kernel32', use_last_error=True)
    kernel.VirtualAlloc.argtypes = [c.c_void_p, c.c_size_t, c.c_uint32, c.c_uint32]
    kernel.VirtualAlloc.restype = c.c_void_p
    kernel.VirtualProtect.argtypes = [c.c_void_p, c.c_size_t, c.c_uint32, c.POINTER(c.c_uint32)]
    kernel.VirtualProtect.restype = c.c_int
    kernel.VirtualFree.argtypes = [c.c_void_p, c.c_size_t, c.c_uint32]
    kernel.FlushInstructionCache.argtypes = [c.c_void_p, c.c_void_p, c.c_size_t]
    kernel.GetCurrentProcess.restype = c.c_void_p
    base = kernel.VirtualAlloc(None, 0x4900000, 0x2000, 1)
    assert base
    pages = set()
    callbacks, allocations, freed, errors, registry = [], {}, set(), [], {}
    quantities = {}
    direction = c.c_ubyte()
    refresh_events = []

    def put(address, fmt, *values):
        data = struct.pack('<' + fmt, *values)
        c.memmove(address, data, len(data))

    def get(address, fmt='Q'):
        return struct.unpack('<' + fmt, c.string_at(address, struct.calcsize('<' + fmt)))[0]

    def commit(rva, size):
        for page in range(rva & ~0xfff, (rva + size + 0xfff) & ~0xfff, 0x1000):
            if page not in pages:
                assert kernel.VirtualAlloc(base + page, 0x1000, 0x1000, 4) == base + page
                pages.add(page)

    def native(rva, size=None):
        if size is None:
            chunk = pe.chunk_of(rva)
            assert chunk and chunk[0] == rva
            size = chunk[1] - rva
        commit(rva, size)
        c.memmove(base + rva, pe.rd(rva, size), size)

    def stub(rva, prototype, callback):
        wrapped = prototype(callback)
        callbacks.append(wrapped)
        raw = b'\x48\xb8' + struct.pack('<Q', c.cast(wrapped, c.c_void_p).value) + b'\xff\xe0'
        commit(rva, len(raw))
        c.memmove(base + rva, raw, len(raw))

    def allocate(size):
        if size != 0x50:
            errors.append(('unexpected allocation', size))
        buffer = c.create_string_buffer(max(size, 0x50))
        address = c.addressof(buffer)
        allocations[address] = buffer
        return address

    def release(address):
        if address not in allocations or address in freed:
            errors.append(('invalid release', address))
        freed.add(address)

    clone_type = c.WINFUNCTYPE(c.c_void_p, c.c_void_p, c.c_void_p)
    destroy_type = c.WINFUNCTYPE(None, c.c_void_p, c.c_ubyte)
    clone = clone_type(base + entry(0x1a23250, 0x1a3bb90))
    destroy = destroy_type(base + entry(0x9f2680, 0x9fc530))

    def insert(table, result, hashed, key, unused, function):
        if table != 0x12345050 or hashed != 0x13579:
            errors.append(('registration parameters', table, hashed))
        text = c.string_at(get(key) if get(key + 24) > 15 else key, get(key + 16))
        object_address = get(function + 56)
        destination = (c.c_uint64 * 8)()
        registry[text] = clone(object_address, c.addressof(destination))
        return result

    def numeric(row, result):
        if row not in quantities:
            errors.append(('unknown numeric row', row))
        put(result, 'q', quantities.get(row, 0))
        return result

    def refresh_direction(table, result, hashed, key, unused, value):
        direction.value = get(value, 'B')
        return result

    def refresh_select(sorter, key):
        refresh_events.append(('select', sorter, key, direction.value))
        direction.value ^= 1

    def refresh_notify(sorter):
        refresh_events.append(('notify', sorter))

    try:
        for rva in [entry(0x19eb880, 0x1a041c0), entry(0x19eef50, 0x1a07890), entry(0x1a23250, 0x1a3bb90), entry(0x1a23190, 0x1a3bad0), entry(0x9f2680, 0x9fc530), entry(0x1a1c210, 0x1a34b50), entry(0x234db70, 0x236f190)]:
            native(rva)
        for rva, size in [(entry(0x21063b0, 0x2120610), 14), (entry(0x2106390, 0x21205f0), 26), (entry(0x27014e0, 0x2724a30), 14),
                          (entry(0x7be460, 0x7c2460), 32), (entry(0x1a26bf0, 0x1a3f530), 10), (entry(0x1a26c20, 0x1a3f560), 10)]:
            native(rva, size)
        for table in [entry(0x47ddc60, 0x4806e78), entry(0x4829e00, 0x4853188), entry(0x4888f00, 0x48b3020), entry(0x47dab00, 0x4803cd8), entry(0x47dbd20, 0x4804e10)]:
            commit(table, 40)
            for index in range(5):
                put(base + table + index * 8, 'Q', base + pe.u64(table + index * 8) - pe.base)
        stub(entry(0x43d95c0, 0x4400340), c.WINFUNCTYPE(c.c_void_p, c.c_size_t), allocate)
        stub(entry(0x43d94b0, 0x4400230), c.WINFUNCTYPE(None, c.c_void_p), release)
        stub(entry(0x3e806f0, 0x3ea7470), c.WINFUNCTYPE(c.c_uint32, c.c_void_p, c.c_void_p, c.c_uint32),
             lambda unused, text, size: 0x13579)
        stub(entry(0x1a25a70, 0x1a3e3b0), c.WINFUNCTYPE(c.c_void_p, c.c_void_p, c.c_void_p, c.c_uint32,
                                     c.c_void_p, c.c_void_p, c.c_void_p), insert)
        for rva in [entry(0x2026020, 0x203fc50), entry(0x2024ca0, 0x203e8d0)]:
            stub(rva, c.WINFUNCTYPE(c.c_void_p, c.c_void_p, c.c_void_p), numeric)
        stub(entry(0x1a190e0, 0x1a31a20), c.WINFUNCTYPE(c.c_void_p, c.c_void_p, c.c_void_p),
             lambda table, key: c.addressof(direction))
        stub(entry(0x1a253e0, 0x1a3dd20), c.WINFUNCTYPE(c.c_void_p, c.c_void_p, c.c_void_p, c.c_uint32,
                                     c.c_void_p, c.c_void_p, c.c_void_p), refresh_direction)
        stub(entry(0x19eb5f0, 0x1a03f30), c.WINFUNCTYPE(None, c.c_void_p, c.c_void_p), refresh_select)
        stub(entry(0x19f91f0, 0x1a11b30), c.WINFUNCTYPE(None, c.c_void_p), refresh_notify)
        for page in pages:
            previous = c.c_uint32()
            assert kernel.VirtualProtect(base + page, 0x1000, 0x20, c.byref(previous))
        assert kernel.FlushInstructionCache(kernel.GetCurrentProcess(), base, 0x4900000)
        register = c.WINFUNCTYPE(None, c.c_void_p, c.c_void_p, c.c_void_p)(base + entry(0x19eef50, 0x1a07890))
        sort = c.WINFUNCTYPE(c.c_void_p, c.c_void_p, c.c_void_p, c.c_void_p)(base + entry(0x1a1c210, 0x1a34b50))
        cases = 0
        for getter_table in [entry(0x4829e00, 0x4853188), entry(0x4888f00, 0x48b3020)]:
            source = c.create_string_buffer(80)
            owner = c.addressof(source)
            put(owner, 'Q', base + entry(0x47ddc60, 0x4806e78))
            put(owner + 8, 'Q', base + getter_table)
            put(owner + 64, 'Q', owner + 8)
            put(owner + 72, 'I', 1)
            for key, heap in [(key, heap) for key in [b'ironroad_work', b'ironroad_share'] for heap in [False, True]]:
                text = c.create_string_buffer(32)
                key_address = c.addressof(text)
                heap_text = c.create_string_buffer(key)
                if heap:
                    put(key_address, 'Q', c.addressof(heap_text))
                else:
                    c.memmove(key_address, key, len(key))
                put(key_address + 16, 'QQ', len(key), 31 if heap else 15)
                temporary = (c.c_uint64 * 8)()
                temporary[7] = clone(owner, c.addressof(temporary))
                temporary_object = temporary[7]
                register(0x12345000, key_address, c.addressof(temporary))
                retained = registry[key]
                assert temporary[7] == 0 and temporary_object in freed and retained not in freed
                assert get(retained + 64) == retained + 8, 'getter clone must not retain temporary storage'
                for count in [0, 1, 5, 32]:
                    rows = [c.create_string_buffer(16) for _ in range(count)]
                    values = [(0, 100000000, 1000000000, 900000000, (1 << 54) + 1)[i % 5]
                              for i in range(count)]
                    original = [c.addressof(row) for row in rows]
                    for row, value in zip(original, values):
                        quantities[row] = value
                        put(row + 8, 'i', 100)
                    for ascending in [0, 1]:
                        array = (c.c_uint64 * count)(*original)
                        argument = c.create_string_buffer(72)
                        put(c.addressof(argument) + 56, 'Q', retained)
                        put(c.addressof(argument) + 64, 'B', ascending)
                        sort(c.addressof(array), c.addressof(array) + count * 8, c.addressof(argument))
                        expected_rows = sorted(original, key=quantities.get, reverse=not ascending)
                        assert list(array) == expected_rows, (getter_table, count, ascending)
                        assert all(get(row + 8, 'i') == 100 for row in original)
                        cases += 1
                destroy(retained, 1)
                assert retained in freed
                del registry[key]
        refresh = c.WINFUNCTYPE(None, c.c_void_p)(base + entry(0x19eb880, 0x1a041c0))
        for heap in [False, True]:
            sorter = c.create_string_buffer(80)
            address = c.addressof(sorter)
            text = c.create_string_buffer(b'ironroad_work')
            key = address + 8
            if heap:
                put(key, 'Q', c.addressof(text))
            else:
                c.memmove(key, b'ironroad_work', 13)
            put(key + 16, 'QQ', 13, 31 if heap else 15)
            for flag in [0, 1]:
                direction.value = flag
                refresh_events.clear()
                before = c.string_at(address, 80)
                refresh(address)
                assert direction.value == flag and c.string_at(address, 80) == before
                assert refresh_events == [('select', address, key, 1-flag), ('notify', address)]
        assert not errors, errors
        assert set(allocations) == freed and not registry, 'native temporary/retained payload leak'
        print(f'PASS native sort ABI: {cases} original ordering cases, exact integer getters, stable ties, '
              'native clone/registration/release and 4 direction-preserving refresh cases; allocation/map/getter fixture services')
    finally:
        kernel.VirtualFree(base, 0, 0x8000)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--exe', type=Path, default=Path(
        r'C:\Program Files (x86)\Steam\steamapps\common\Victoria 3\binaries\victoria3.exe'))
    parser.add_argument('--profile', choices=('1.15.1', '1.15.3'), default='1.15.3')
    args = parser.parse_args()
    run(args.exe, args.profile)
