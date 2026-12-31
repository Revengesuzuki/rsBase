// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Gets the Lichess puzzle file ready for the import: downloads it with curl and unpacks the .zst with ruzstd, which
//! is pure Rust and needs nothing else installed on Windows. Both run on a background thread; the UI polls `stage()`
//! and can cancel. rsengine's `pzimport` then reads the unpacked .csv.

use std::fs::File;
use std::io::{BufReader, BufWriter, Read, Write};
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Duration;

/// The only address from which this module downloads (the file is CC0)
pub const PUZZLE_URL: &str = "https://database.lichess.org/lichess_db_puzzle.csv.zst";
pub const ZST_NAME: &str = "lichess_db_puzzle.csv.zst";
pub const CSV_NAME: &str = "lichess_db_puzzle.csv";
/// Refuse anything larger. The real file is far smaller, so a bigger one is not the puzzle file.
const MAX_DOWNLOAD: u64 = 1 << 30;

#[derive(Clone, Debug, PartialEq)]
pub enum Stage {
    /// bytes so far, and the total (0 when the server did not say)
    Download(u64, u64),
    /// compressed bytes read so far, and the compressed size
    Unpack(u64, u64),
    /// the unpacked .csv is ready for pzimport
    Ready(PathBuf),
    Failed(String),
    Cancelled,
}

pub struct PzFetch { stage: Arc<Mutex<Stage>>, cancel: Arc<AtomicBool> }

impl PzFetch {
    pub fn stage(&self) -> Stage { self.stage.lock().map(|s| s.clone()).unwrap_or(Stage::Failed("internal error".into())) }
    pub fn cancel(&self) { self.cancel.store(true, Ordering::Relaxed); }

    /// Downloads the puzzle file into `dir` and unpacks it there.
    pub fn download(dir: PathBuf, wake: impl Fn() + Send + 'static) -> PzFetch {
        Self::run(Stage::Download(0, 0), wake, move |st, cancel| {
            let zst = dir.join(ZST_NAME);
            download_to(&zst, st, cancel)?;
            let csv = dir.join(CSV_NAME);
            let r = unpack(&zst, &csv, st, cancel);
            // the .zst is no longer needed
            let _ = std::fs::remove_file(&zst);
            r.map(|_| csv)
        })
    }

    /// Unpacks a .zst that the user picked. The .csv goes to `dir`, and the picked file is left alone.
    pub fn unpack_file(src: PathBuf, dir: PathBuf, wake: impl Fn() + Send + 'static) -> PzFetch {
        Self::run(Stage::Unpack(0, 0), wake, move |st, cancel| {
            let csv = dir.join(CSV_NAME);
            unpack(&src, &csv, st, cancel).map(|_| csv)
        })
    }

    fn run(first: Stage, wake: impl Fn() + Send + 'static, job: impl FnOnce(&Arc<Mutex<Stage>>, &AtomicBool) -> Result<PathBuf, String> + Send + 'static) -> PzFetch {
        let stage = Arc::new(Mutex::new(first));
        let cancel = Arc::new(AtomicBool::new(false));
        let (st, c) = (stage.clone(), cancel.clone());
        std::thread::spawn(move || {
            let end = match job(&st, &c) {
                Ok(p) => Stage::Ready(p),
                Err(_) if c.load(Ordering::Relaxed) => Stage::Cancelled,
                Err(e) => Stage::Failed(e),
            };
            if let Ok(mut s) = st.lock() { *s = end; }
            wake();
        });
        PzFetch { stage, cancel }
    }
}

fn set(st: &Arc<Mutex<Stage>>, s: Stage) { if let Ok(mut x) = st.lock() { *x = s; } }

/// A program of Windows itself, by its full path
#[cfg(windows)]
pub(crate) fn windows_file(name: &str) -> Option<PathBuf> {
    std::env::var_os("SystemRoot").map(|r| PathBuf::from(r).join(name)).filter(|p| p.is_file())
}

#[allow(unused_mut)]
pub(crate) fn curl_cmd() -> Command {
    // Windows looks for a bare "curl" in the app's own folder before System32. With the full path of the system's
    // copy, a curl.exe that somebody put next to rsbase.exe is never run.
    #[cfg(windows)]
    let mut cmd = Command::new(windows_file("System32\\curl.exe").unwrap_or_else(|| "curl".into()));
    #[cfg(not(windows))]
    let mut cmd = Command::new("curl");
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        cmd.creation_flags(0x0800_0000); // CREATE_NO_WINDOW
    }
    cmd
}

/// The size that the server announces in answer to a HEAD request (0 when unknown)
fn remote_size() -> u64 {
    let out = curl_cmd().args(["-sS", "-I", "-L", "--fail", "--proto", "=https", "--proto-redir", "=https", "--max-time", "30", "-A", crate::online::USER_AGENT, PUZZLE_URL]).output();
    let Ok(out) = out else { return 0 };
    content_length(&String::from_utf8_lossy(&out.stdout))
}

/// The last Content-Length in the headers. After redirects the last one belongs to the file.
pub fn content_length(headers: &str) -> u64 {
    headers.lines().filter_map(|l| {
        let (k, v) = l.split_once(':')?;
        if k.trim().eq_ignore_ascii_case("content-length") { v.trim().parse().ok() } else { None }
    }).next_back().unwrap_or(0)
}

fn download_to(dst: &Path, st: &Arc<Mutex<Stage>>, cancel: &AtomicBool) -> Result<(), String> {
    let total = remote_size();
    let part = dst.with_extension("zst.part");
    let _ = std::fs::remove_file(&part);
    let mut child = curl_cmd()
        .args(["-sS", "-L", "--fail", "--proto", "=https", "--proto-redir", "=https", "--max-filesize", &MAX_DOWNLOAD.to_string(), "-A", crate::online::USER_AGENT, "-o"])
        .arg(&part).arg(PUZZLE_URL)
        .stdout(Stdio::null()).stderr(Stdio::piped())
        .spawn().map_err(|_| "curl was not found. It normally ships with Windows 10/11, macOS and Linux.".to_string())?;
    loop {
        if cancel.load(Ordering::Relaxed) {
            let _ = child.kill();
            let _ = child.wait();
            let _ = std::fs::remove_file(&part);
            return Err("cancelled".into());
        }
        let got = std::fs::metadata(&part).map(|m| m.len()).unwrap_or(0);
        set(st, Stage::Download(got, total));
        match child.try_wait() {
            Ok(Some(status)) => {
                if !status.success() {
                    let mut err = String::new();
                    if let Some(mut e) = child.stderr.take() { let _ = e.read_to_string(&mut err); }
                    let _ = std::fs::remove_file(&part);
                    return Err(if crate::online::refused(&err) { crate::online::REFUSED.into() } else if crate::online::no_connection(&err) { "No internet connection, or database.lichess.org cannot be reached".into() } else { format!("Download failed: {}", err.trim()) });
                }
                break;
            }
            Ok(None) => std::thread::sleep(Duration::from_millis(250)),
            Err(e) => return Err(format!("Download failed: {e}")),
        }
    }
    let got = std::fs::metadata(&part).map(|m| m.len()).unwrap_or(0);
    if got == 0 || (total > 0 && got != total) { let _ = std::fs::remove_file(&part); return Err("The download stopped before the end; try again".into()); }
    let _ = std::fs::remove_file(dst);
    std::fs::rename(&part, dst).map_err(|e| format!("Could not save the puzzle file: {e}"))
}

/// Counts the compressed bytes read and checks whether the user pressed Stop.
struct Counting<'a, R: Read> { inner: R, read: u64, total: u64, st: &'a Arc<Mutex<Stage>>, cancel: &'a AtomicBool, last: u64 }
impl<R: Read> Read for Counting<'_, R> {
    fn read(&mut self, buf: &mut [u8]) -> std::io::Result<usize> {
        if self.cancel.load(Ordering::Relaxed) { return Err(std::io::Error::other("cancelled")); }
        let n = self.inner.read(buf)?;
        self.read += n as u64;
        if self.read - self.last >= 1 << 20 { self.last = self.read; set(self.st, Stage::Unpack(self.read, self.total)); }
        Ok(n)
    }
}

/// The unpacked puzzle file has about 1 GB. A file that unpacks to more than this limit is something else and is
/// stopped before it fills the disk.
const MAX_UNPACKED: u64 = 4 << 30;

struct Capped { inner: File, left: u64 }

impl Write for Capped {
    fn write(&mut self, buf: &[u8]) -> std::io::Result<usize> {
        if buf.len() as u64 > self.left { return Err(std::io::Error::other("it unpacks to more than 4 GB")); }
        let n = self.inner.write(buf)?;
        self.left -= n as u64;
        Ok(n)
    }
    fn flush(&mut self) -> std::io::Result<()> { self.inner.flush() }
}

/// Why a .zst could not be unpacked: its first bytes are no zstd frame, or it breaks off or is wrong further on
pub enum Unzstd { NotZstd(String), Damaged(String) }

/// Unpacks zstd data and returns the number of frames. A .zst can contain several frames one after another. Lichess
/// packs with pzstd, which also writes small "skippable" frames between them. ruzstd reports those as an error with
/// their length, so they are skipped here.
pub fn unzstd(input: &mut impl std::io::BufRead, out: &mut impl Write) -> Result<u32, Unzstd> {
    use ruzstd::decoding::errors::{FrameDecoderError, ReadFrameHeaderError};
    let mut frames = 0;
    loop {
        if input.fill_buf().map_err(|e| Unzstd::Damaged(e.to_string()))?.is_empty() { break; }
        match ruzstd::decoding::StreamingDecoder::new(&mut *input) {
            Ok(mut dec) => {
                std::io::copy(&mut dec, out).map_err(|e| Unzstd::Damaged(e.to_string()))?;
                frames += 1;
            }
            Err(FrameDecoderError::ReadFrameHeaderError(ReadFrameHeaderError::SkipFrame { length, .. })) => {
                std::io::copy(&mut input.by_ref().take(length as u64), &mut std::io::sink()).map_err(|e| Unzstd::Damaged(e.to_string()))?;
            }
            Err(e) => return Err(if frames == 0 { Unzstd::NotZstd(e.to_string()) } else { Unzstd::Damaged(e.to_string()) }),
        }
    }
    Ok(frames)
}

pub fn unpack(src: &Path, dst: &Path, st: &Arc<Mutex<Stage>>, cancel: &AtomicBool) -> Result<(), String> {
    let r = unpack_inner(src, dst, st, cancel);
    if r.is_err() { let _ = std::fs::remove_file(dst); }
    r
}

fn unpack_inner(src: &Path, dst: &Path, st: &Arc<Mutex<Stage>>, cancel: &AtomicBool) -> Result<(), String> {
    let total = std::fs::metadata(src).map(|m| m.len()).map_err(|e| format!("Could not open the puzzle file: {e}"))?;
    let f = File::open(src).map_err(|e| format!("Could not open the puzzle file: {e}"))?;
    let mut input = BufReader::with_capacity(1 << 20, Counting { inner: f, read: 0, total, st, cancel, last: 0 });
    let file = File::create(dst).map_err(|e| format!("Could not write the unpacked file: {e}"))?;
    let mut out = BufWriter::with_capacity(1 << 20, Capped { inner: file, left: MAX_UNPACKED });
    let damaged = |e: String| if cancel.load(Ordering::Relaxed) { "cancelled".to_string() } else { format!("The puzzle file is damaged: {e}") };
    let frames = unzstd(&mut input, &mut out).map_err(|e| match e { Unzstd::NotZstd(e) => format!("The puzzle file is damaged: {e}"), Unzstd::Damaged(e) => damaged(e) })?;
    out.flush().map_err(|e| format!("Could not write the unpacked file: {e}"))?;
    if frames == 0 { return Err("The puzzle file is empty".into()); }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn unpack_frames_and_headers() {
        let dir = std::env::temp_dir().join(format!("rs-pzfetch-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        // a skippable frame (as pzstd writes them), then two frames back to back
        let a = "PuzzleId,FEN,Moves\n00008,fen1,e2e4 e7e5\n";
        let b = "0000D,fen2,d2d4 d7d5\n";
        let mut z = vec![0x50, 0x2A, 0x4D, 0x18, 4, 0, 0, 0, 1, 2, 3, 4];
        z.extend(ruzstd::encoding::compress_to_vec(a.as_bytes(), ruzstd::encoding::CompressionLevel::Fastest));
        z.extend(ruzstd::encoding::compress_to_vec(b.as_bytes(), ruzstd::encoding::CompressionLevel::Fastest));
        let src = dir.join("p.csv.zst");
        std::fs::write(&src, &z).unwrap();
        let st = Arc::new(Mutex::new(Stage::Unpack(0, 0)));
        let no = AtomicBool::new(false);
        let dst = dir.join("p.csv");
        unpack(&src, &dst, &st, &no).unwrap();
        assert_eq!(std::fs::read_to_string(&dst).unwrap(), format!("{a}{b}"));
        // not a zstd file: an error, and no incomplete file is left behind
        std::fs::write(&src, b"PuzzleId,FEN\n").unwrap();
        assert!(unpack(&src, &dst, &st, &no).is_err());
        assert!(!dst.exists());
        // stopped by the user
        std::fs::write(&src, &z).unwrap();
        let yes = AtomicBool::new(true);
        assert!(unpack(&src, &dst, &st, &yes).is_err());
        assert!(!dst.exists());
        let _ = std::fs::remove_dir_all(&dir);
        assert_eq!(content_length("HTTP/2 302\r\ncontent-length: 0\r\n\r\nHTTP/2 200\r\nContent-Length: 281234567\r\n"), 281234567);
        assert_eq!(content_length("HTTP/2 200\r\n"), 0);
    }
}
