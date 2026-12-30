//! STL, the usual format for printers in three dimensions: nothing but triangles.

use super::{MOST_TRIANGLES, Model, Point};
use crate::Problem;

pub(super) fn read(bytes: &[u8], go_on: &mut dyn FnMut() -> bool) -> Result<Model, Problem> {
    let mut model = Model {
        is_z_up: true,
        ..Model::default()
    };
    let count = bytes
        .get(80..84)
        .map(|count| u32::from_le_bytes([count[0], count[1], count[2], count[3]]));
    // The other kind begins with "solid", but many files of this kind do so too.
    let is_binary =
        count.is_some_and(|count| bytes.len() as u64 >= 84 + u64::from(count) * 50 && count > 0);
    let is_letters = bytes.trim_ascii_start().starts_with(b"solid")
        && !bytes.iter().take(2000).any(|byte| *byte == 0);
    if is_binary && !is_letters {
        for (index, triangle) in bytes[84..]
            .chunks_exact(50)
            .take(count.unwrap_or(0) as usize)
            .enumerate()
        {
            if index % 100_000 == 0 && !go_on() {
                return Err(Problem::Stopped);
            }
            if index >= MOST_TRIANGLES {
                return Err(Problem::TooLarge);
            }
            let number = |at: usize| {
                f32::from_le_bytes([
                    triangle[at],
                    triangle[at + 1],
                    triangle[at + 2],
                    triangle[at + 3],
                ])
            };
            // The first three numbers are the direction, which the corners tell as well.
            add(
                &mut model,
                [12, 24, 36].map(|at| [number(at), number(at + 4), number(at + 8)]),
            );
        }
        return Ok(model);
    }
    if !is_letters {
        return Err(Problem::Broken);
    }
    let mut corners = Vec::with_capacity(3);
    for (index, line) in bytes
        .split(|byte| matches!(byte, b'\n' | b'\r'))
        .enumerate()
    {
        if index % 200_000 == 0 && !go_on() {
            return Err(Problem::Stopped);
        }
        let line = line.trim_ascii();
        if let Some(rest) = line.strip_prefix(b"vertex") {
            let rest = std::str::from_utf8(rest).map_err(|_| Problem::Broken)?;
            let mut numbers = rest.split_ascii_whitespace().map(str::parse::<f32>);
            let mut next = || numbers.next().and_then(Result::ok).ok_or(Problem::Broken);
            corners.push([next()?, next()?, next()?]);
        } else if line.starts_with(b"endloop") {
            // A shape with more corners is cut into triangles.
            for at in 2..corners.len() {
                if model.triangles.len() >= MOST_TRIANGLES {
                    return Err(Problem::TooLarge);
                }
                add(&mut model, [corners[0], corners[at - 1], corners[at]]);
            }
            corners.clear();
        }
    }
    Ok(model)
}

fn add(model: &mut Model, corners: [Point; 3]) {
    let first = model.points.len() as u32;
    model.points.extend(corners);
    model.triangles.push([first, first + 1, first + 2]);
}

#[cfg(test)]
mod tests {
    use super::super::tests::yes;
    use super::*;

    #[test]
    fn both_kinds() {
        let text = b"solid a\n facet normal 0 0 1\n  outer loop\n   vertex 0 0 0\n   vertex 1e0 0 0\n   vertex 1 1 0\n   vertex \
                     0 1 -.5\n  endloop\n endfacet\nendsolid a\n";
        let model = read(text, &mut yes).unwrap();
        assert_eq!((model.points.len(), model.points[5]), (6, [0.0, 1.0, -0.5]));
        assert_eq!(model.triangles, [[0, 1, 2], [3, 4, 5]]);

        let mut bytes = b"solid, but of the other kind".to_vec();
        bytes.resize(80, 0);
        bytes.extend(1_u32.to_le_bytes());
        for number in 0..12_u8 {
            bytes.extend(f32::from(number).to_le_bytes());
        }
        bytes.extend([0, 0]);
        let model = read(&bytes, &mut yes).unwrap();
        assert_eq!(
            model.points,
            [[3.0, 4.0, 5.0], [6.0, 7.0, 8.0], [9.0, 10.0, 11.0]]
        );
        assert!(read(&bytes[..100], &mut yes).is_err());
        assert!(matches!(read(&bytes, &mut || false), Err(Problem::Stopped)));
    }
}
