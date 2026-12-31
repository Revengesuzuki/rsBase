// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// rsBase, an open-source chess analysis and database app for rsengine.
// Release builds for Windows open no console window.
#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]
#![allow(clippy::too_many_arguments, deprecated)]

mod a11y;
mod accounts;
mod anacache;
mod patterns;
mod progress;
mod query;
mod app;
mod badges;
mod board;
mod chess;
mod commentary;
mod crashlog;
mod datafolder;
mod dgt;
mod engines;
mod eco;
mod engine;
mod epub;
mod gfx;
mod gif;
mod i18n;
mod online;
mod onewindow;
mod overflow;
mod icons;
mod keyfocus;
mod pattern;
mod printdoc;
mod pieces;
#[cfg(test)]
mod livetest;
mod amfetch;
mod pzfetch;
mod tbfetch;
mod tdfetch;
mod pzcheck;
mod review;
mod batch;
mod rsdb;
mod settings;
mod sound;
mod style;
mod theme;
mod trainlogic;
mod update;
mod wheel;
mod widgets;

fn main() -> eframe::Result<()> {
    // Opened by a double click on a game, rsBase starts in the folder of that file. Windows would look there too for a
    // library that a graphics driver or a system part asks for; not from here on.
    #[cfg(windows)]
    {
        extern "system" { fn SetDllDirectoryW(path: *const u16) -> i32; }
        unsafe { SetDllDirectoryW([0u16].as_ptr()); }
    }
    let args: Vec<String> = std::env::args().collect();
    // an update asks the new program for this before it takes its place
    if args.len() == 2 && args[1] == "--version" { println!("rsBase {}", env!("CARGO_PKG_VERSION")); return Ok(()); }
    // for developers: read a PGN file and write it back
    if args.len() == 3 && args[1] == "--pgn-rewrite" {
        let t = std::fs::read_to_string(&args[2]).unwrap_or_default();
        let (games, errs) = chess::pgn::parse_pgn(&t);
        let mut out = String::new();
        for g in &games { out.push_str(&chess::pgn::write_pgn(g, true, true)); out.push('\n'); }
        print!("{out}");
        eprintln!("{} games, {} errors", games.len(), errs.len());
        return Ok(());
    }
    let file = std::env::args_os().nth(1).map(std::path::PathBuf::from).filter(|p| !p.as_os_str().is_empty() && !p.as_os_str().to_string_lossy().starts_with('-'));
    if !onewindow::claim(&settings::data_dir(), file.as_deref()) {
        eprintln!("rsBase is already open");
        return Ok(());
    }
    datafolder::arrive(&settings::data_dir());
    crashlog::install_panic_hook();
    if update::recover(file.as_deref()) { return Ok(()); }
    let fixed = std::env::var("RSBASE_SIZE").ok().and_then(|s| { let (w, h) = s.split_once('x')?; Some([w.parse().ok()?, h.parse().ok()?]) });
    let icon = app::decode_png(include_bytes!("../assets/img/logo.png")).map(|img| egui::IconData { rgba: img.pixels().iter().flat_map(|c| c.to_srgba_unmultiplied()).collect(), width: img.size()[0] as u32, height: img.size()[1] as u32 });
    // Opens maximized, so that the board is never cut off. The normal size of 1380 x 880 is too tall for a screen of
    // 1366 x 768 or one scaled to 150%, and is used when the window is restored.
    let mut vp = egui::ViewportBuilder::default().with_title("rsBase").with_inner_size(fixed.unwrap_or([1380.0, 880.0])).with_min_inner_size([1000.0, 660.0]).with_drag_and_drop(true);
    if fixed.is_none() { vp = vp.with_maximized(true); }
    if let Some(i) = icon { vp = vp.with_icon(std::sync::Arc::new(i)); }
    let opts = eframe::NativeOptions { viewport: vp, centered: true, multisampling: 0, ..Default::default() };
    let done = eframe::run_native("rsBase", opts, Box::new(|cc| {
        onewindow::listen(settings::data_dir(), cc.egui_ctx.clone());
        Ok(Box::new(app::RsApp::new(cc)))
    }));
    match &done {
        Ok(()) => update::opened(),
        // a version that has just been installed goes back to the one before it
        Err(_) if update::back(file.as_deref()) => return Ok(()),
        Err(e) => no_window(&e.to_string()),
    }
    let again = update::install();
    if let Err(e) = datafolder::finish(&settings::standard_dir(), &settings::data_dir()) {
        crashlog::record(&mut settings::Store::load(), "app", &format!("data folder: {e}"), "");
        settings::Store::flush();
    }
    if let Some(p) = again { onewindow::release(); update::start(&p, None); }
    done
}

/// The window could not be opened. A release build on Windows has no console, so without a message box rsBase would
/// close without a word.
fn no_window(error: &str) {
    let mut store = settings::Store::load();
    crashlog::record(&mut store, "app", error, "");
    settings::Store::flush();
    if cfg!(target_os = "linux") { return; }   // the error is on the terminal, and a dialog needs a running portal
    i18n::init(&i18n::pick_language(&settings::Settings::load().lang, &i18n::system_language()));
    let text = i18n::t("rsBase could not open its window. It draws with OpenGL, and a newer graphics driver usually helps.");
    rfd::MessageDialog::new().set_level(rfd::MessageLevel::Error).set_title("rsBase").set_description(format!("{text}\n\n{error}")).show();
}
