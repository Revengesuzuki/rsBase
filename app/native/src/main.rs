// rsBase, an open-source chess analysis and database app for rsengine.
// Release builds for Windows open no console window.
#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]
#![allow(clippy::too_many_arguments, deprecated)]

mod a11y;
mod app;
mod badges;
mod board;
mod chess;
mod commentary;
mod crashlog;
mod dgt;
mod engines;
mod eco;
mod engine;
mod gfx;
mod i18n;
mod online;
mod overflow;
mod icons;
mod pattern;
mod printdoc;
mod pieces;
mod pzfetch;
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
mod widgets;

fn main() -> eframe::Result<()> {
    let args: Vec<String> = std::env::args().collect();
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
    crashlog::install_panic_hook();
    let fixed = std::env::var("RSBASE_SIZE").ok().and_then(|s| { let (w, h) = s.split_once('x')?; Some([w.parse().ok()?, h.parse().ok()?]) });
    let icon = app::decode_png(include_bytes!("../assets/img/logo.png")).map(|img| egui::IconData { rgba: img.pixels().iter().flat_map(|c| c.to_srgba_unmultiplied()).collect(), width: img.size()[0] as u32, height: img.size()[1] as u32 });
    // Opens maximized, so that the board is never cut off. The normal size of 1380 x 880 is too tall for a screen of
    // 1366 x 768 or one scaled to 150%, and is used when the window is restored.
    let mut vp = egui::ViewportBuilder::default().with_title("rsBase").with_inner_size(fixed.unwrap_or([1380.0, 880.0])).with_min_inner_size([1000.0, 660.0]).with_drag_and_drop(true);
    if fixed.is_none() { vp = vp.with_maximized(true); }
    if let Some(i) = icon { vp = vp.with_icon(std::sync::Arc::new(i)); }
    let opts = eframe::NativeOptions { viewport: vp, centered: true, multisampling: 0, ..Default::default() };
    eframe::run_native("rsBase", opts, Box::new(|cc| Ok(Box::new(app::RsApp::new(cc)))))
}
