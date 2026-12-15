// Idiomatic multi-threaded Rust reference implementation of 1BRC (zero external crates).
// Uses mmap, std::thread::scope, HashMap with a fast FxHasher (zero-alloc hit lookups),
// fixed-point tenths, and sort_unstable_by.

use std::collections::HashMap;
use std::env;
use std::fs::File;
use std::hash::{BuildHasherDefault, Hasher};
use std::io::{self, BufWriter, Write};
use std::os::fd::AsRawFd;
use std::ptr;
use std::slice;
use std::thread;

const PROT_READ: i32 = 1;
const MAP_PRIVATE: i32 = 2;

unsafe extern "C" {
    fn mmap(addr: *mut u8, len: usize, prot: i32, flags: i32, fd: i32, offset: i64) -> *mut u8;
    fn munmap(addr: *mut u8, len: usize) -> i32;
}

struct Mmap {
    ptr: *mut u8,
    len: usize,
}

unsafe impl Sync for Mmap {}
unsafe impl Send for Mmap {}

impl Mmap {
    fn open(path: &str) -> io::Result<Self> {
        let file = File::open(path)?;
        let len = file.metadata()?.len() as usize;
        if len == 0 {
            return Ok(Self {
                ptr: ptr::null_mut(),
                len: 0,
            });
        }
        let ptr = unsafe { mmap(ptr::null_mut(), len, PROT_READ, MAP_PRIVATE, file.as_raw_fd(), 0) };
        if ptr as isize == -1 {
            return Err(io::Error::last_os_error());
        }
        Ok(Self { ptr, len })
    }

    fn as_slice(&self) -> &[u8] {
        if self.len == 0 {
            &[]
        } else {
            unsafe { slice::from_raw_parts(self.ptr, self.len) }
        }
    }
}

impl Drop for Mmap {
    fn drop(&mut self) {
        if !self.ptr.is_null() && self.len > 0 {
            unsafe {
                munmap(self.ptr, self.len);
            }
        }
    }
}

#[derive(Default)]
struct FxHasher(u64);

impl Hasher for FxHasher {
    #[inline]
    fn write(&mut self, mut bytes: &[u8]) {
        const K: u64 = 0x517cc1b727220a95;
        let mut h = self.0;
        while bytes.len() >= 8 {
            let word = u64::from_ne_bytes(bytes[..8].try_into().unwrap());
            h = (h.rotate_left(5) ^ word).wrapping_mul(K);
            bytes = &bytes[8..];
        }
        for &b in bytes {
            h = (h.rotate_left(5) ^ (b as u64)).wrapping_mul(K);
        }
        self.0 = h;
    }

    #[inline]
    fn finish(&self) -> u64 {
        self.0
    }
}

type FastMap<'a> = HashMap<&'a [u8], Stat, BuildHasherDefault<FxHasher>>;

#[derive(Clone, Copy)]
struct Stat {
    min: i32,
    max: i32,
    sum: i64,
    count: u64,
}

#[inline]
fn parse_temp(data: &[u8], mut pos: usize) -> (i32, usize) {
    let n = data.len();
    let neg = pos < n && data[pos] == b'-';
    if neg {
        pos += 1;
    }
    let t = if pos + 2 < n && data[pos + 1] == b'.' {
        let v = (data[pos] - b'0') as i32 * 10 + (data[pos + 2] - b'0') as i32;
        pos += 3;
        v
    } else if pos + 3 < n && data[pos + 2] == b'.' {
        let v = (data[pos] - b'0') as i32 * 100
            + (data[pos + 1] - b'0') as i32 * 10
            + (data[pos + 3] - b'0') as i32;
        pos += 4;
        v
    } else {
        let mut v = 0i32;
        while pos < n && data[pos] != b'\n' {
            let b = data[pos];
            if b.is_ascii_digit() {
                v = v * 10 + (b - b'0') as i32;
            }
            pos += 1;
        }
        v
    };
    if pos < n && data[pos] == b'\r' {
        pos += 1;
    }
    if pos < n && data[pos] == b'\n' {
        pos += 1;
    }
    (if neg { -t } else { t }, pos)
}

fn process_chunk<'a>(chunk: &'a [u8]) -> FastMap<'a> {
    let mut map: FastMap<'a> = HashMap::with_capacity_and_hasher(512, Default::default());
    let mut pos = 0;
    let n = chunk.len();
    while pos < n {
        let Some(rel) = chunk[pos..].iter().position(|&b| b == b';') else {
            break;
        };
        let name = &chunk[pos..pos + rel];
        let (temp, next) = parse_temp(chunk, pos + rel + 1);
        if !name.is_empty() {
            if let Some(st) = map.get_mut(name) {
                if temp < st.min {
                    st.min = temp;
                }
                if temp > st.max {
                    st.max = temp;
                }
                st.sum += temp as i64;
                st.count += 1;
            } else {
                map.insert(
                    name,
                    Stat {
                        min: temp,
                        max: temp,
                        sum: temp as i64,
                        count: 1,
                    },
                );
            }
        }
        pos = next;
    }
    map
}

fn round_mean_tenths(sum: i64, count: u64) -> i32 {
    let c = count as i64;
    let num = sum * 2 + c;
    let den = c * 2;
    if num >= 0 {
        (num / den) as i32
    } else {
        -((-num + den - 1) / den) as i32
    }
}

fn write_tenths(out: &mut impl Write, mut v: i32) -> io::Result<()> {
    if v < 0 {
        out.write_all(b"-")?;
        v = -v;
    }
    write!(out, "{}.{}", v / 10, v % 10)
}

fn default_threads() -> usize {
    if let Ok(env) = env::var("BRC_THREADS") {
        if let Ok(v) = env.parse::<usize>() {
            if (1..=256).contains(&v) {
                return v;
            }
        }
    }
    thread::available_parallelism().map(|n| n.get()).unwrap_or(1)
}

fn main() -> io::Result<()> {
    let mut nthreads = default_threads();
    let mut path: Option<String> = None;
    let mut args = env::args().skip(1);
    while let Some(arg) = args.next() {
        if arg == "-j" || arg == "--threads" {
            if let Some(v) = args.next().and_then(|s| s.parse::<usize>().ok()) {
                if (1..=256).contains(&v) {
                    nthreads = v;
                }
            }
        } else {
            path = Some(arg);
        }
    }
    let Some(path) = path else {
        eprintln!("Usage: ref-rust [-j THREADS] <measurements.txt>");
        std::process::exit(2);
    };

    let map = Mmap::open(&path)?;
    let data = map.as_slice();
    if data.is_empty() {
        println!("{{}}");
        return Ok(());
    }
    if data.len() < 1024 * 1024 {
        nthreads = 1;
    }

    let mut chunks = Vec::with_capacity(nthreads);
    let mut pos = 0;
    for i in 0..nthreads {
        if pos >= data.len() {
            break;
        }
        let mut end = (data.len() * (i + 1)) / nthreads;
        if end < data.len() {
            if let Some(rel) = data[end..].iter().position(|&b| b == b'\n') {
                end = end + rel + 1;
            } else {
                end = data.len();
            }
        }
        chunks.push(&data[pos..end]);
        pos = end;
    }

    let partials: Vec<FastMap<'_>> = thread::scope(|s| {
        let handles: Vec<_> = chunks
            .into_iter()
            .map(|c| s.spawn(move || process_chunk(c)))
            .collect();
        handles.into_iter().map(|h| h.join().unwrap()).collect()
    });

    let mut merged: FastMap<'_> = HashMap::with_capacity_and_hasher(512, Default::default());
    for part in partials {
        for (name, st) in part {
            merged
                .entry(name)
                .and_modify(|e| {
                    if st.min < e.min {
                        e.min = st.min;
                    }
                    if st.max > e.max {
                        e.max = st.max;
                    }
                    e.sum += st.sum;
                    e.count += st.count;
                })
                .or_insert(st);
        }
    }

    let mut entries: Vec<(&[u8], Stat)> = merged.into_iter().collect();
    entries.sort_unstable_by(|a, b| a.0.cmp(b.0));

    let stdout = io::stdout();
    let mut out = BufWriter::with_capacity(65536, stdout.lock());
    out.write_all(b"{")?;
    for (i, (name, st)) in entries.iter().enumerate() {
        if i > 0 {
            out.write_all(b", ")?;
        }
        out.write_all(name)?;
        out.write_all(b"=")?;
        write_tenths(&mut out, st.min)?;
        out.write_all(b"/")?;
        write_tenths(&mut out, round_mean_tenths(st.sum, st.count))?;
        out.write_all(b"/")?;
        write_tenths(&mut out, st.max)?;
    }
    out.write_all(b"}\n")?;
    out.flush()
}
