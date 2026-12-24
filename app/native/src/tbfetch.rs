// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Downloads the Syzygy tables for three to five pieces (about 1 GB) from the Lichess mirror, for a package of rsBase
//! that comes without them. Every file is checked against the SHA-256 list of the repository. The files are collected
//! in "syzygy.part" in the data folder, which becomes "syzygy" when all of them are there, so the engine never sees an
//! incomplete set. A download that was stopped goes on where it was.

use std::io::Read;
use std::path::{Path, PathBuf};
use std::process::Stdio;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Duration;

const SUMS: &str = include_str!("../../../tablebases/SHA256SUMS");
const SERVER: &str = "https://tablebase.lichess.ovh/tables/standard/";
/// The largest table is far smaller. A bigger answer is not a table.
const MAX_FILE: u64 = 200 << 20;
/// Files per run of curl, which keeps one connection open for them
const BATCH: usize = 12;

#[derive(Clone, Debug, PartialEq)]
pub enum Stage {
    /// files so far, and all of them
    Download(usize, usize),
    Ready,
    Failed(String),
    Cancelled,
}

pub struct TbFetch { stage: Arc<Mutex<Stage>>, cancel: Arc<AtomicBool> }

impl TbFetch {
    pub fn start(data: PathBuf, wake: impl Fn() + Send + 'static) -> TbFetch {
        let list = files(SUMS);
        let stage = Arc::new(Mutex::new(Stage::Download(0, list.len())));
        let cancel = Arc::new(AtomicBool::new(false));
        let (st, c) = (stage.clone(), cancel.clone());
        std::thread::spawn(move || {
            let set = |s: Stage| { *st.lock().unwrap_or_else(|e| e.into_inner()) = s; wake(); };
            let end = match fetch(&data, &list, SERVER, "=https", &c, &|n| set(Stage::Download(n, list.len()))) {
                Ok(()) => Stage::Ready,
                Err(_) if c.load(Ordering::Relaxed) => Stage::Cancelled,
                Err(e) => Stage::Failed(e),
            };
            set(end);
        });
        TbFetch { stage, cancel }
    }
    pub fn stage(&self) -> Stage { self.stage.lock().unwrap_or_else(|e| e.into_inner()).clone() }
    pub fn cancel(&self) { self.cancel.store(true, Ordering::Relaxed); }
}

/// A download that is under way ends with the window.
impl Drop for TbFetch { fn drop(&mut self) { self.cancel(); } }

/// Where a finished download is
pub fn dir(data: &Path) -> PathBuf { data.join("syzygy") }

fn files(sums: &str) -> Vec<(String, String)> {
    sums.lines().filter_map(|l| {
        let mut w = l.split_whitespace();
        let (sum, name) = (w.next()?, w.next()?.trim_start_matches('*'));
        let plain = name.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'.') && (name.ends_with(".rtbw") || name.ends_with(".rtbz"));
        (sum.len() == 64 && plain).then(|| (sum.to_ascii_lowercase(), name.to_string()))
    }).collect()
}

fn fetch(data: &Path, list: &[(String, String)], server: &str, proto: &str, cancel: &AtomicBool, progress: &dyn Fn(usize)) -> Result<(), String> {
    let part = data.join("syzygy.part");
    std::fs::create_dir_all(&part).map_err(|e| e.to_string())?;
    let mut done = 0;
    let mut open: Vec<&(String, String)> = vec![];
    for f in list {
        if cancel.load(Ordering::Relaxed) { return Err("cancelled".into()); }
        if sha256_file(&part.join(&f.1)).is_ok_and(|s| s == f.0) { done += 1; progress(done); } else { open.push(f); }
    }
    for batch in open.chunks(BATCH) {
        // without --fail-early, curl reports only how the last file of the batch went
        let mut cmd = crate::pzfetch::curl_cmd();
        cmd.args(["-sS", "-L", "--fail", "--fail-early", "--proto", proto, "--proto-redir", proto, "--retry", "3", "--connect-timeout", "30",
            "--speed-limit", "1000", "--speed-time", "60", "--max-filesize", &MAX_FILE.to_string(), "-A", crate::online::USER_AGENT]);
        for (_, name) in batch {
            let sub = if name.ends_with(".rtbw") { "3-4-5-wdl" } else { "3-4-5-dtz" };
            cmd.arg("-o").arg(part.join(name)).arg(format!("{server}{sub}/{name}"));
        }
        let mut child = cmd.stdout(Stdio::null()).stderr(Stdio::piped()).spawn().map_err(|_| "curl was not found. It normally ships with Windows 10/11, macOS and Linux.".to_string())?;
        let ok = loop {
            if cancel.load(Ordering::Relaxed) {
                let _ = child.kill();
                let _ = child.wait();
                return Err("cancelled".into());
            }
            match child.try_wait() {
                Ok(Some(s)) => break s.success(),
                Ok(None) => std::thread::sleep(Duration::from_millis(50)),
                Err(e) => return Err(e.to_string()),
            }
        };
        if !ok {
            let mut err = String::new();
            if let Some(mut e) = child.stderr.take() { let _ = e.read_to_string(&mut err); }
            return Err(if crate::online::refused(&err) { crate::online::REFUSED.into() } else if crate::online::no_connection(&err) { "No internet connection, or the site cannot be reached".into() } else { err.lines().next().unwrap_or("Download failed").trim().to_string() });
        }
        for (sum, name) in batch {
            let p = part.join(name);
            if sha256_file(&p).map_err(|e| e.to_string())? != *sum {
                let _ = std::fs::remove_file(&p);
                return Err(format!("The downloaded file is damaged: {name}"));
            }
            done += 1;
            progress(done);
        }
    }
    let end = dir(data);
    if end.exists() { std::fs::remove_dir_all(&end).map_err(|e| e.to_string())?; }
    std::fs::rename(&part, &end).map_err(|e| e.to_string())
}

fn sha256_file(p: &Path) -> std::io::Result<String> {
    let mut f = std::fs::File::open(p)?;
    let mut h = Sha256::new();
    let mut buf = vec![0u8; 1 << 18];
    loop {
        let n = f.read(&mut buf)?;
        if n == 0 { return Ok(h.finish()); }
        h.update(&buf[..n]);
    }
}

/// SHA-256 (FIPS 180-4)
struct Sha256 { h: [u32; 8], buf: Vec<u8>, len: u64 }

const K: [u32; 64] = [
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
];

impl Sha256 {
    fn new() -> Sha256 { Sha256 { h: [0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19], buf: vec![], len: 0 } }
    fn update(&mut self, mut d: &[u8]) {
        self.len += d.len() as u64;
        if !self.buf.is_empty() {
            let n = (64 - self.buf.len()).min(d.len());
            self.buf.extend_from_slice(&d[..n]);
            d = &d[n..];
            if self.buf.len() < 64 { return; }
            let b = std::mem::take(&mut self.buf);
            self.block(&b);
        }
        let whole = d.chunks_exact(64);
        self.buf.extend_from_slice(whole.remainder());
        for b in whole { self.block(b); }
    }
    fn block(&mut self, b: &[u8]) {
        let mut w = [0u32; 64];
        for (x, c) in w.iter_mut().zip(b.chunks_exact(4)) { *x = u32::from_be_bytes([c[0], c[1], c[2], c[3]]); }
        for i in 16..64 {
            let s0 = w[i - 15].rotate_right(7) ^ w[i - 15].rotate_right(18) ^ (w[i - 15] >> 3);
            let s1 = w[i - 2].rotate_right(17) ^ w[i - 2].rotate_right(19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16].wrapping_add(s0).wrapping_add(w[i - 7]).wrapping_add(s1);
        }
        let mut v = self.h;
        for i in 0..64 {
            let s1 = v[4].rotate_right(6) ^ v[4].rotate_right(11) ^ v[4].rotate_right(25);
            let ch = (v[4] & v[5]) ^ (!v[4] & v[6]);
            let t1 = v[7].wrapping_add(s1).wrapping_add(ch).wrapping_add(K[i]).wrapping_add(w[i]);
            let s0 = v[0].rotate_right(2) ^ v[0].rotate_right(13) ^ v[0].rotate_right(22);
            let maj = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
            v = [t1.wrapping_add(s0.wrapping_add(maj)), v[0], v[1], v[2], v[3].wrapping_add(t1), v[4], v[5], v[6]];
        }
        for (h, x) in self.h.iter_mut().zip(v) { *h = h.wrapping_add(x); }
    }
    fn finish(mut self) -> String {
        let bits = self.len * 8;
        let mut end = vec![0x80u8];
        end.resize(if self.buf.len() < 56 { 56 - self.buf.len() } else { 120 - self.buf.len() }, 0);
        end.extend_from_slice(&bits.to_be_bytes());
        self.update(&end);
        self.h.iter().map(|x| format!("{x:08x}")).collect()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::Write;

    fn sha(b: &[u8]) -> String { let mut h = Sha256::new(); for c in b.chunks(37) { h.update(c); } h.finish() }

    #[test]
    fn sha256_of_the_published_examples() {
        assert_eq!(sha(b""), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
        assert_eq!(sha(b"abc"), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
        assert_eq!(sha(b"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"), "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
        assert_eq!(sha(&vec![b'a'; 1_000_000]), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    }

    #[test]
    fn the_list_has_every_table() {
        let l = files(SUMS);
        assert_eq!(l.len(), 290);
        assert!(files("00  ../evil.rtbw\n").is_empty());
    }

    /// Answers every request with the file name repeated; `bad` is sent damaged, and nothing from `refuse_from` on.
    fn server(bad: &'static str, refuse: &'static str) -> String {
        let l = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
        let at = format!("http://{}/", l.local_addr().unwrap());
        std::thread::spawn(move || for s in l.incoming() {
            let Ok(mut s) = s else { return };
            let mut b = [0u8; 4096];
            let n = s.read(&mut b).unwrap_or(0);
            let req = String::from_utf8_lossy(&b[..n]).to_string();
            let name = req.split_whitespace().nth(1).and_then(|p| p.rsplit('/').next()).unwrap_or("").to_string();
            let body = if name == bad { "damaged".into() } else { name.repeat(1000) };
            let head = if name == refuse { "HTTP/1.1 404 Not Found" } else { "HTTP/1.1 200 OK" };
            let _ = write!(s, "{head}\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{body}", body.len());
        });
        at
    }

    #[test]
    fn only_a_complete_and_whole_set_is_used() {
        let data = std::env::temp_dir().join(format!("rsbase-tb-{}", std::process::id()));
        std::fs::create_dir_all(&data).unwrap();
        let list: Vec<(String, String)> = (0..30).map(|i| { let n = format!("K{i}vK.rtbw"); (sha(n.repeat(1000).as_bytes()), n) }).collect();
        let go = |s: &str, c: bool| { let seen = std::cell::Cell::new(0); (fetch(&data, &list, s, "=http", &AtomicBool::new(c), &|n| seen.set(n)), seen.get()) };
        // the 404 comes in the second batch, the first one stays
        let (r, n) = go(&server("", "K20vK.rtbw"), false);
        assert!(r.is_err() && n == 12 && !dir(&data).exists(), "{r:?} {n}");
        let (r, _) = go(&server("K25vK.rtbw", ""), false);
        assert_eq!(r, Err("The downloaded file is damaged: K25vK.rtbw".into()));
        assert!(!dir(&data).exists() && !data.join("syzygy.part").join("K25vK.rtbw").exists());
        // half a file, as after a crash
        std::fs::write(data.join("syzygy.part").join("K3vK.rtbw"), "K3vK").unwrap();
        assert!(go(&server("", ""), true).0.is_err());
        assert_eq!(go(&server("", ""), false), (Ok(()), 30));
        assert!(dir(&data).join("K3vK.rtbw").exists() && !data.join("syzygy.part").exists());
        std::fs::remove_dir_all(&data).unwrap();
    }
}
