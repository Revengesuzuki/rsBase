// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Writes an animated GIF: one palette for all pictures, and after the first picture only the pixels that changed.

use std::collections::HashMap;

pub struct Frame { pub rgb: Vec<[u8; 3]>, pub ms: u32 }

/// `None` when there is no picture, or when one has another size.
pub fn encode(w: usize, h: usize, frames: &[Frame]) -> Option<Vec<u8>> {
    if frames.is_empty() || w == 0 || h == 0 || w > 65535 || h > 65535 || frames.iter().any(|f| f.rgb.len() != w * h) { return None; }
    let (palette, index) = palette(frames);
    let word = |v: usize| (v as u16).to_le_bytes();
    let mut out = b"GIF89a".to_vec();
    out.extend(word(w)); out.extend(word(h));
    out.extend([0xF7, 0, 0]);
    for i in 0..256 { out.extend(palette.get(i).copied().unwrap_or([0; 3])); }
    out.extend(b"\x21\xFF\x0BNETSCAPE2.0\x03\x01\0\0\0");
    let mut before: Option<&Frame> = None;
    for f in frames {
        // the box around what changed; a picture that is the same as the last one still needs its time
        let (mut x0, mut y0, mut x1, mut y1) = (0, 0, w - 1, h - 1);
        if let Some(b) = before {
            (x0, y0, x1, y1) = (w, h, 0, 0);
            for (i, _) in f.rgb.iter().zip(&b.rgb).enumerate().filter(|(_, (a, b))| a != b) {
                let (x, y) = (i % w, i / w);
                (x0, y0, x1, y1) = (x0.min(x), y0.min(y), x1.max(x), y1.max(y));
            }
            if x0 > x1 { (x0, y0, x1, y1) = (0, 0, 0, 0); }
        }
        let mut pixels = Vec::with_capacity((x1 - x0 + 1) * (y1 - y0 + 1));
        for y in y0..=y1 { for i in y * w + x0..=y * w + x1 { pixels.push(if before.is_some_and(|b| b.rgb[i] == f.rgb[i]) { CLEAR } else { index[&f.rgb[i]] }); } }
        out.extend([0x21, 0xF9, 4, if before.is_some() { 5 } else { 4 }]);
        out.extend(word((f.ms / 10).clamp(2, 65535) as usize));
        out.extend([CLEAR, 0, 0x2C]);
        for v in [x0, y0, x1 - x0 + 1, y1 - y0 + 1] { out.extend(word(v)); }
        out.extend([0, 8]);
        for part in lzw(&pixels).chunks(255) { out.push(part.len() as u8); out.extend(part); }
        out.push(0);
        before = Some(f);
    }
    out.push(0x3B);
    Some(out)
}

/// The colour number that means "as it was"
const CLEAR: u8 = 255;

/// At most 255 colours and the number of each colour of the pictures. The most frequent colours are taken as they are,
/// as long as they are far enough from the ones before; every other colour becomes its nearest neighbour.
fn palette(frames: &[Frame]) -> (Vec<[u8; 3]>, HashMap<[u8; 3], u8>) {
    let mut count: HashMap<[u8; 3], u32> = HashMap::new();
    for f in frames { for c in &f.rgb { *count.entry(*c).or_default() += 1; } }
    let mut colors: Vec<_> = count.into_iter().collect();
    colors.sort_by_key(|&(c, n)| (std::cmp::Reverse(n), c));
    let far = |a: [u8; 3], b: [u8; 3]| (0..3).map(|i| (a[i] as i32 - b[i] as i32).pow(2)).sum::<i32>();
    let mut gap = 0;
    let taken = loop {
        let mut taken: Vec<[u8; 3]> = vec![];
        for &(c, _) in &colors { if taken.iter().all(|&p| far(p, c) > gap) { taken.push(c); if taken.len() > 255 { break; } } }
        if taken.len() <= 255 { break taken; }
        gap = gap * 2 + 3;
    };
    let index = colors.iter().map(|&(c, _)| (c, (0..taken.len()).min_by_key(|&i| far(taken[i], c)).unwrap_or(0) as u8)).collect();
    (taken, index)
}

/// The compression of GIF for 8-bit pixels: codes of 9 to 12 bits, lowest bit first
fn lzw(pixels: &[u8]) -> Vec<u8> {
    const RESET: u32 = 256;
    let (mut out, mut hold, mut bits, mut width) = (vec![], 0u32, 0, 9);
    let mut put = |code: u32, width: u32| {
        hold |= code << bits;
        bits += width;
        while bits >= 8 { out.push(hold as u8); hold >>= 8; bits -= 8; }
    };
    let mut table: HashMap<(u32, u8), u32> = HashMap::new();
    let mut next = RESET + 2;
    put(RESET, width);
    let mut cur = u32::from(pixels[0]);
    for &p in &pixels[1..] {
        if let Some(&code) = table.get(&(cur, p)) { cur = code; continue; }
        put(cur, width);
        if next < 4096 {
            if next == 1 << width { width += 1; }
            table.insert((cur, p), next);
            next += 1;
        } else {
            put(RESET, width);
            table.clear();
            (next, width) = (RESET + 2, 9);
        }
        cur = u32::from(p);
    }
    put(cur, width);
    if next == 1 << width && width < 12 { width += 1; }
    put(RESET + 1, width);
    put(0, 7);
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Reads a file that `encode` wrote, as any viewer does, and returns the pictures.
    fn decode(d: &[u8]) -> Vec<Vec<[u8; 3]>> {
        let word = |i: usize| u16::from_le_bytes([d[i], d[i + 1]]) as usize;
        let (w, h) = (word(6), word(8));
        let color = |c: usize| [d[13 + c * 3], d[14 + c * 3], d[15 + c * 3]];
        let (mut i, mut screen, mut out, mut clear) = (13 + 768, vec![[0; 3]; w * h], vec![], None);
        loop {
            match d[i] {
                0x3B => return out,
                0x21 => { if d[i + 1] == 0xF9 { clear = (d[i + 3] & 1 == 1).then_some(d[i + 6] as usize); } i += 2; while d[i] != 0 { i += d[i] as usize + 1; } i += 1; }
                _ => {
                    let (x, y, fw, fh) = (word(i + 1), word(i + 3), word(i + 5), word(i + 7));
                    i += 11;
                    let mut data: Vec<u8> = vec![];
                    while d[i] != 0 { data.extend(&d[i + 1..=i + d[i] as usize]); i += d[i] as usize + 1; }
                    i += 1;
                    let (mut at, mut width, mut table, mut prev, mut px): (usize, usize, Vec<Vec<usize>>, Vec<usize>, Vec<usize>) = (0, 9, vec![], vec![], vec![]);
                    loop {
                        let code = (0..width).map(|b| (data[(at + b) / 8] as usize >> ((at + b) % 8) & 1) << b).sum::<usize>();
                        at += width;
                        if code == 257 { break; }
                        if code == 256 { table = (0..258).map(|c| vec![c]).collect(); width = 9; prev.clear(); continue; }
                        let s = if code < table.len() { table[code].clone() } else { let mut s = prev.clone(); s.push(prev[0]); s };
                        if !prev.is_empty() && table.len() < 4096 { let mut n = prev.clone(); n.push(s[0]); table.push(n); if table.len() == 1 << width && width < 12 { width += 1; } }
                        px.extend(&s);
                        prev = s;
                    }
                    assert_eq!(px.len(), fw * fh);
                    for (k, &c) in px.iter().enumerate() { if Some(c) != clear { screen[(y + k / fw) * w + x + k % fw] = color(c); } }
                    out.push(screen.clone());
                }
            }
        }
    }

    #[test]
    fn the_pictures_come_back() {
        // noise fills the table of codes several times; few colours, so the palette is exact
        let mut seed = 7u32;
        let mut frame = |colors: u32| Frame { rgb: (0..90 * 70).map(|_| { seed = seed.wrapping_mul(1_103_515_245).wrapping_add(12345); let c = (seed >> 16) % colors; [c as u8, 255 - c as u8, 40] }).collect(), ms: 500 };
        let mut frames = vec![frame(200), frame(3), frame(200)];
        let mut same = frames[2].rgb.clone();
        frames.push(Frame { rgb: same.clone(), ms: 500 });
        same[90 * 30 + 12] = [1, 254, 40];
        frames.push(Frame { rgb: same, ms: 500 });
        let back = decode(&encode(90, 70, &frames).unwrap());
        assert_eq!(back.len(), 5);
        for (a, b) in frames.iter().zip(&back) { assert!(a.rgb == *b); }
        assert!(encode(90, 71, &frames).is_none() && encode(90, 70, &[]).is_none());
    }

    #[test]
    fn many_colors_become_the_nearest_of_255() {
        let rgb: Vec<[u8; 3]> = (0..4096u32).map(|i| [(i % 16 * 17) as u8, (i / 16 % 16 * 17) as u8, (i / 256 * 17) as u8]).collect();
        let back = decode(&encode(64, 64, &[Frame { rgb: rgb.clone(), ms: 1000 }]).unwrap());
        assert!(rgb.iter().zip(&back[0]).all(|(a, b)| (0..3).all(|i| a[i].abs_diff(b[i]) < 70)));
    }
}
