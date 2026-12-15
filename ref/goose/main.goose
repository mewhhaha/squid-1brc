// Idiomatic multi-threaded Goose implementation of the One Billion Row Challenge.
// Uses native Goose threads (thread_fn / thread_spawn / qput / qget), flat
// open-addressed Entry[16384] tables, fixed-point tenths, exact 1BRC rounding,
// and in-place stdlib pdqsort.

import std;
import os;
import binary;

extern fn brc_open(path: const u8[:]) -> i64;
extern fn brc_size(fd: i64) -> i64;
extern fn brc_pread(fd: i64, offset: i64, buf: u8[:]) -> i64;
extern fn brc_close(fd: i64);

const TABLE_CAP: i64 = 16384;
const TABLE_MASK: i64 = 16383;
const READ_BUF_LEN: i64 = 524288; // 512 KiB per worker (L2-resident)

struct Entry {
    hash: u64 = 0,
    name_off: i64 = 0,
    name_len: i64 = 0,
    min_t: i32 = 0,
    max_t: i32 = 0,
    sum: i64 = 0,
    count: u64 = 0,
}

root struct Table {
    entries: Entry[16384] = [Entry { .. }; 16384],
    used: i64[>..] = [],
    names: u8[>..] = [],
}

struct SortKey {
    off: i64 = 0,
    len: i64 = 0,
    slot: i64 = 0,
}

fn hash_name(data: const u8[:], start: i64, len: i64) -> u64 {
    var h: u64 = 14695981039346656037; // 0xcbf29ce484222325
    let end = start + len;
    var i = start;
    while i < end {
        h = (h ^ (data[i] as u64)) * 1099511628211; // 0x100000001b3
        i += 1;
    }
    return h ^ (h >> 32);
}

fn parse_temp(data: const u8[:], start: i64) -> i32, i64 {
    let lim = data.len;
    var p = start;
    var neg = false;
    if p < lim && data[p] == '-' {
        neg = true;
        p += 1;
    }
    var t: i32 = 0;
    if p + 2 < lim && data[p + 1] == '.' {
        t = ((data[p] - '0') as i32) * 10 + ((data[p + 2] - '0') as i32);
        p += 3;
    } else if p + 3 < lim && data[p + 2] == '.' {
        t = ((data[p] - '0') as i32) * 100 + ((data[p + 1] - '0') as i32) * 10 + ((data[p + 3] - '0') as i32);
        p += 4;
    } else {
        while p < lim && data[p] != '\n' {
            let c = data[p];
            if c >= '0' && c <= '9' {
                t = t * 10 + ((c - '0') as i32);
            }
            p += 1;
        }
    }
    if p < lim && data[p] == '\r' { p += 1; }
    if p < lim && data[p] == '\n' { p += 1; }
    if neg { return -t, p; }
    return t, p;
}

fn upsert_entry(t: Table&, name: const u8[:], h: u64, min_t: i32, max_t: i32, sum: i64, count: u64) {
    let len = name.len;
    if len == 0 { return; }
    var slot = (h as! i64) & TABLE_MASK;
    loop {
        let e .= t.entries[slot];
        if e.name_len == 0 {
            let off = t.names.len;
            t.names.append(name);
            e.hash = h;
            e.name_off = off;
            e.name_len = len;
            e.min_t = min_t;
            e.max_t = max_t;
            e.sum = sum;
            e.count = count;
            t.used.push(slot);
            return;
        }
        if e.hash == h && e.name_len == len && t.names[e.name_off..e.name_off + len] == name {
            if min_t < e.min_t { e.min_t = min_t; }
            if max_t > e.max_t { e.max_t = max_t; }
            e.sum += sum;
            e.count += count;
            return;
        }
        slot = (slot + 1) & TABLE_MASK;
    }
}

fn process_buffer(t: Table&, buf: const u8[:]) {
    let lim = buf.len;
    var p = 0;
    while p < lim {
        var semi = p;
        var h: u64 = 14695981039346656037;
        while semi < lim {
            let b = buf[semi];
            if b == ';' { break; }
            h = (h ^ (b as u64)) * 1099511628211;
            semi += 1;
        }
        if semi >= lim { break; }
        let name_len = semi - p;
        let temp, next_p = parse_temp(buf, semi + 1);
        if name_len > 0 {
            let mixed = h ^ (h >> 32);
            var slot = (mixed as! i64) & TABLE_MASK;
            loop {
                let e .= t.entries[slot];
                if e.name_len == 0 {
                    let off = t.names.len;
                    t.names.append(buf[p..semi]);
                    e.hash = mixed;
                    e.name_off = off;
                    e.name_len = name_len;
                    e.min_t = temp;
                    e.max_t = temp;
                    e.sum = temp;
                    e.count = 1;
                    t.used.push(slot);
                    break;
                }
                if e.hash == mixed && e.name_len == name_len && t.names[e.name_off..e.name_off + name_len] == buf[p..semi] {
                    if temp < e.min_t { e.min_t = temp; }
                    if temp > e.max_t { e.max_t = temp; }
                    e.sum += temp;
                    e.count += 1;
                    break;
                }
                slot = (slot + 1) & TABLE_MASK;
            }
        }
        p = next_p;
    }
}

fn process_range(t: Table&, fd: i64, start: i64, end: i64) {
    var buf: u8[..524288] = [];
    buf.resize(READ_BUF_LEN, 0);
    var off = start;
    while off < end {
        let want = min(READ_BUF_LEN, end - off);
        let got = brc_pread(fd, off, buf[..want]);
        if got <= 0 { break; }
        var lim = got;
        if off + got < end {
            // Stop at the last complete newline so lines never straddle reads.
            while lim > 0 && buf[lim - 1] != '\n' {
                lim -= 1;
            }
            if lim == 0 { lim = got; }
        }
        process_buffer(t, buf[..lim]);
        off += lim;
    }
}

fn serialize_table(t: Table&, out: u8[>..]&) {
    binary::write_u32le(out, t.used.len as u32);
    for i in 0..t.used.len {
        let e .= t.entries[t.used[i]];
        binary::write_u32le(out, e.name_len as u32);
        out.append(t.names[e.name_off..e.name_off + e.name_len]);
        binary::write_i32le(out, e.min_t);
        binary::write_i32le(out, e.max_t);
        binary::write_i64le(out, e.sum);
        binary::write_u64le(out, e.count);
    }
}

fn merge_serialized(t: Table&, data: const u8[:]) {
    var pos = 0;
    let n = data.len;
    if pos + 4 > n { return; }
    let count = binary::u32le(data, pos) as i64;
    pos += 4;
    for _ in 0..count {
        let name_len = binary::u32le(data, pos) as i64;
        pos += 4;
        let name = data[pos..pos + name_len];
        pos += name_len;
        let min_t = binary::u32le(data, pos) as! i32;
        let max_t = binary::u32le(data, pos + 4) as! i32;
        let sum = binary::u64le(data, pos + 8) as! i64;
        let cnt = binary::u64le(data, pos + 16);
        pos += 24;
        let h = hash_name(name, 0, name_len);
        upsert_entry(t, name, h, min_t, max_t, sum, cnt);
    }
}

thread_fn worker(fd: i64, start: i64, end: i64) {
    var table = Table { .. };
    process_range(table, fd, start, end);
    var out: u8[>..] = [];
    serialize_table(table, out);
    qput(out);
}

fn find_newline_after(fd: i64, pos: i64, size: i64) -> i64 {
    var probe: u8[..4096] = [];
    probe.resize(4096, 0);
    var off = pos;
    while off < size {
        let want = min(4096, size - off);
        let got = brc_pread(fd, off, probe[..want]);
        if got <= 0 { return size; }
        for i in 0..got {
            if probe[i] == '\n' {
                return off + i + 1;
            }
        }
        off += got;
    }
    return size;
}

fn round_mean_tenths(sum: i64, count: u64) -> i32 {
    let c = count as i64;
    let num = sum * 2 + c;
    let den = c * 2;
    if num >= 0 {
        return (num / den) as i32;
    }
    return (-(((-num) + den - 1) / den)) as i32;
}

fn append_tenths(out: u8[>..]&, tenths: i32) {
    var v = tenths;
    if v < 0 {
        out.push('-');
        v = -v;
    }
    format(out, v / 10, ".", v % 10);
}

fn default_threads() -> i64 {
    var env_val: u8[>..] = [];
    if env("BRC_THREADS", env_val) {
        let v, ok = parse_int(env_val);
        if ok && v >= 1 && v <= 256 {
            return v;
        }
    }
    let hw = hardware_threads();
    if hw >= 1 && hw <= 256 { return hw; }
    return 1;
}

fn main() {
    let argv = args();
    var nthreads = default_threads();
    var path: const u8[:] = "";
    var i = 1;
    while i < argv.len {
        let a = argv[i];
        if (a == "-j" || a == "--threads") && i + 1 < argv.len {
            i += 1;
            let v, ok = parse_int(argv[i]);
            if ok && v >= 1 && v <= 256 {
                nthreads = v;
            }
        } else {
            path = a;
        }
        i += 1;
    }
    if path.len == 0 {
        write_stderr("Usage: ref-goose [-j THREADS] <measurements.txt>\n");
        exit(2);
    }

    let fd = brc_open(path);
    if fd < 0 {
        write_stderr("ref-goose: failed to open file\n");
        exit(1);
    }
    let size = brc_size(fd);
    if size < 0 {
        brc_close(fd);
        write_stderr("ref-goose: failed to stat file\n");
        exit(1);
    }
    if size == 0 {
        brc_close(fd);
        write_stdout("{}\n");
        return;
    }

    if size < 1048576 {
        nthreads = 1;
    }

    var starts: i64[>..] = [];
    var ends: i64[>..] = [];
    var pos = 0;
    for k in 0..nthreads {
        if pos >= size { break; }
        var end = (size * (k + 1)) / nthreads;
        if end < size {
            end = find_newline_after(fd, end, size);
        }
        starts.push(pos);
        ends.push(end);
        pos = end;
    }

    let actual = starts.len;
    var handles: i64[>..] = [];
    for k in 1..actual {
        handles.push(thread_spawn(worker, fd, starts[k], ends[k]));
    }

    // Run chunk 0 on the main thread, then merge worker summaries.
    var merged = Table { .. };
    process_range(merged, fd, starts[0], ends[0]);

    for _ in 1..actual {
        let summary = qget<u8[>..]>();
        merge_serialized(merged, summary);
    }
    for k in 0..handles.len {
        thread_wait(handles[k]);
    }
    brc_close(fd);

    var keys: SortKey[>..] = [];
    for k in 0..merged.used.len {
        let slot = merged.used[k];
        let e .= merged.entries[slot];
        keys.push(SortKey { off: e.name_off, len: e.name_len, slot: slot });
    }
    sort(keys[..]) { a, b =>
        compare(merged.names[a.off..a.off + a.len], merged.names[b.off..b.off + b.len]) < 0
    };

    var out: u8[>..] = [];
    out.push('{');
    for k in 0..keys.len {
        if k > 0 { out.append(", "); }
        let key = keys[k];
        let e .= merged.entries[key.slot];
        out.append(merged.names[key.off..key.off + key.len]);
        out.push('=');
        append_tenths(out, e.min_t);
        out.push('/');
        append_tenths(out, round_mean_tenths(e.sum, e.count));
        out.push('/');
        append_tenths(out, e.max_t);
    }
    out.append("}\n");
    write_stdout(out);
}
