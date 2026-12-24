// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Gives the Windows exe its icon and file details
fn main() {
    #[cfg(windows)]
    {
        let mut res = winresource::WindowsResource::new();
        res.set_icon("assets/img/icon.ico");
        res.set("ProductName", "rsBase");
        res.set("FileDescription", "rsBase chess analysis and database");
        let _ = res.compile();
    }
}
