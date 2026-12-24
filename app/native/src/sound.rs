// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Sounds of the board (move, capture, castle, check, checkmate, stalemate): the rsBase set that is packed into the
//! exe, or the user's own files in the folder sounds next to the app.

use std::io::Cursor;
use std::sync::mpsc::{channel, Sender};
use std::time::Duration;


fn packed(kind: &str) -> &'static [u8] {
    match kind {
        "capture" => include_bytes!("../assets/sounds/capture.wav"),
        "castle" => include_bytes!("../assets/sounds/castle.wav"),
        "check" => include_bytes!("../assets/sounds/check.wav"),
        "checkmate" => include_bytes!("../assets/sounds/checkmate.wav"),
        "stalemate" => include_bytes!("../assets/sounds/stalemate.wav"),
        _ => include_bytes!("../assets/sounds/move.wav"),
    }
}

/// The user's own sound file (sounds\move.wav ...), for the set "files"
fn own_file(kind: &str) -> Option<Vec<u8>> {
    let dir = std::env::current_exe().ok()?.parent()?.join("sounds");
    let names: Vec<&str> = if kind == "checkmate" || kind == "stalemate" { vec![kind, "end"] } else { vec![kind] };
    for n in names { for ext in ["wav", "mp3", "ogg"] { if let Ok(b) = std::fs::read(dir.join(format!("{n}.{ext}"))) { return Some(b); } } }
    None
}

/// Sounds play on a thread of their own, so that a missing audio device never blocks the interface.
pub struct Sound { tx: Option<Sender<(String, f32, String)>> }

impl Sound {
    pub fn new() -> Sound {
        let (tx, rx) = channel::<(String, f32, String)>();
        let ok = std::thread::Builder::new().name("sound".into()).spawn(move || {
            let Ok(stream) = rodio::DeviceSinkBuilder::open_default_sink() else { while rx.recv().is_ok() {} return };
            let mut sinks: Vec<rodio::Player> = vec![];
            while let Ok((kind, vol, set)) = rx.recv() {
                sinks.retain(|s| !s.empty());
                let bytes = if set == "files" { own_file(&kind).unwrap_or_else(|| packed(&kind).to_vec()) } else { packed(&kind).to_vec() };
                if let Ok(src) = rodio::Decoder::new(Cursor::new(bytes)) {
                    let sink = rodio::Player::connect_new(stream.mixer());
                    sink.set_volume(vol);
                    sink.append(src);
                    sinks.push(sink);
                }
            }
        }).is_ok();
        Sound { tx: if ok { Some(tx) } else { None } }
    }
    /// kind: move, capture, castle, check, checkmate or stalemate; volume 0..1
    pub fn play(&self, kind: &str, volume: f32, set: &str) {
        if volume <= 0.0 { return; }
        if let Some(tx) = &self.tx { let _ = tx.send((kind.to_string(), volume.min(1.0), set.to_string())); }
    }
    pub fn play_later(&self, kind: &str, volume: f32, set: &str, ms: u64) {
        if let Some(tx) = self.tx.clone() {
            let (k, s) = (kind.to_string(), set.to_string());
            std::thread::spawn(move || { std::thread::sleep(Duration::from_millis(ms)); let _ = tx.send((k, volume.min(1.0), s)); });
        }
    }
}

/// The sound for a move, chosen from its SAN
pub fn for_san(san: &str) -> &'static str {
    if san.is_empty() { return "move"; }
    if san.ends_with('+') || san.ends_with('#') { return "check"; }
    if san.starts_with("O-O") { return "castle"; }
    if san.contains('x') { return "capture"; }
    "move"
}
