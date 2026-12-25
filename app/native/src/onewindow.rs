// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! One rsBase at a time. Settings, repertoire, puzzles and open tabs are read once and written as a whole, so of two
//! open windows the one that saved last would undo the work of the other. A second start hands its file to the window
//! that is already open, brings that window to the front and ends.

use std::fs::File;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering::Relaxed};
use std::sync::Mutex;
use std::time::Duration;

const EVERY: Duration = Duration::from_millis(250);

/// The lock of this process. The system releases it when the process ends, also after a crash.
static LOCK: Mutex<Option<File>> = Mutex::new(None);
/// A file that a second start has asked for
static ASKED: Mutex<Option<PathBuf>> = Mutex::new(None);

static RELEASED: AtomicBool = AtomicBool::new(false);

/// Before this process starts rsBase again and ends: the new one opens its own window.
pub fn release() {
    RELEASED.store(true, Relaxed);
    if let Ok(mut l) = LOCK.lock() { *l = None; }
}

fn request_path(dir: &Path) -> PathBuf { dir.join("open.request") }

/// The lock on the data folder, or None if another rsBase holds it. A folder that cannot be locked (some network
/// drives) gives Some(None): then rsBase starts as it always has.
fn lock(dir: &Path) -> Option<Option<File>> {
    let Ok(f) = File::options().create(true).truncate(false).write(true).open(dir.join("rsbase.lock")) else { return Some(None) };
    match f.try_lock() {
        Ok(()) => Some(Some(f)),
        Err(std::fs::TryLockError::WouldBlock) => None,
        Err(_) => Some(None),
    }
}

/// True if this process should open its window. If not, the open window has been given `file`.
pub fn claim(dir: &Path, file: Option<&Path>) -> bool {
    let request = request_path(dir);
    let mut got = lock(dir);
    if got.is_none() {
        let text = file.map(|f| std::path::absolute(f).unwrap_or_else(|_| f.to_path_buf()).to_string_lossy().to_string()).unwrap_or_default();
        if crate::settings::write_atomic(&request, &text).is_err() { return false; }
        // The other rsBase may be closing at this moment. Then the lock becomes free, and this one opens after all.
        for _ in 0..20 {
            std::thread::sleep(EVERY);
            if !request.exists() { return false; }
            got = lock(dir);
            if got.is_some() { break; }
        }
    }
    let Some(f) = got else { return false };
    let _ = std::fs::remove_file(&request);
    if let Ok(mut l) = LOCK.lock() { *l = f; }
    true
}

/// The request of a second start, once: Some("") if it named no file
fn take_request(dir: &Path) -> Option<String> {
    let p = request_path(dir);
    let text = std::fs::read_to_string(&p).ok()?;
    std::fs::remove_file(&p).ok()?;
    Some(text)
}

/// Waits for second starts for as long as the window is open.
pub fn listen(dir: PathBuf, ctx: egui::Context) {
    std::thread::spawn(move || loop {
        std::thread::sleep(EVERY);
        if RELEASED.load(Relaxed) { return; }
        let Some(text) = take_request(&dir) else { continue };
        if !text.is_empty() { if let Ok(mut a) = ASKED.lock() { *a = Some(PathBuf::from(text)); } }
        ctx.send_viewport_cmd(egui::ViewportCommand::Minimized(false));
        ctx.send_viewport_cmd(egui::ViewportCommand::Focus);
        ctx.request_repaint();
    });
}

/// The file that a second start has asked for, once
pub fn asked_file() -> Option<PathBuf> { ASKED.lock().ok()?.take() }

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_second_start_hands_its_file_over() {
        let dir = std::env::temp_dir().join(format!("rsbase-one-window-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let first = lock(&dir).unwrap().unwrap();
        let (d, game) = (dir.clone(), dir.join("game.pgn"));
        let second = std::thread::spawn(move || claim(&d, Some(&game)));
        let mut text = None;
        for _ in 0..200 {
            text = take_request(&dir);
            if text.is_some() { break; }
            std::thread::sleep(Duration::from_millis(20));
        }
        assert_eq!(text.unwrap(), dir.join("game.pgn").to_string_lossy());
        assert!(!second.join().unwrap());

        // the first window closes while the second one waits
        let d = dir.clone();
        let second = std::thread::spawn(move || claim(&d, None));
        std::thread::sleep(Duration::from_millis(100));
        drop(first);
        assert!(second.join().unwrap() && !request_path(&dir).exists());
        assert!(lock(&dir).is_none());
        *LOCK.lock().unwrap() = None;
        std::fs::remove_dir_all(&dir).unwrap();
    }
}
