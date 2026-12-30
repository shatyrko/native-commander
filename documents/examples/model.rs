//! Draws a model into a picture (PPM): `model FILE PICTURE [TURN TILT]`.
use std::time::Instant;

use nc_documents::{Model, View};

fn main() {
    let words: Vec<String> = std::env::args().skip(1).collect();
    let started = Instant::now();
    let model = match Model::open(words[0].as_ref(), &mut || true) {
        Ok(model) => model,
        Err(problem) => return eprintln!("{problem}"),
    };
    let read = started.elapsed();
    let number = |at: usize, usual| {
        words
            .get(at)
            .and_then(|word| word.parse().ok())
            .unwrap_or(usual)
    };
    let mut view = View {
        turn: number(2, 0.6),
        tilt: number(3, 0.4),
        zoom: 1.0,
        shift: [0.0; 2],
        color: 0xffb8_c4d0,
        is_fine: false,
    };
    let (width, height) = (1200, 900);
    let mut pixels = vec![0; width * height];
    let mut took = |view: &View| {
        let started = Instant::now();
        for _ in 0..5 {
            model.draw(view, &mut pixels, width);
        }
        started.elapsed() / 5
    };
    let rough = took(&view);
    view.is_fine = true;
    let fine = took(&view);
    eprintln!(
        "{} triangles, {:?}, read {read:?}, rough {rough:?}, fine {fine:?}",
        model.triangles(),
        model.size()
    );
    let mut out = format!("P6 {width} {height} 255\n").into_bytes();
    for pixel in pixels {
        let paper = (255 - (pixel >> 24)) * 0x20 / 255;
        out.extend([16, 8, 0].map(|shift| ((pixel >> shift & 0xff) + paper) as u8));
    }
    let _ = std::fs::write(&words[1], out);
}
