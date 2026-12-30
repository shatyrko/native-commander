//! OBJ, a list of points and of the shapes between them, in letters. The colors stand in a second file beside it.

use std::collections::HashMap;
use std::path::Path;

use super::{MOST_TRIANGLES, Model, color_of};
use crate::Problem;

/// Files with colors are short.
const LONGEST: u64 = 4 << 20;

pub(super) fn read(
    bytes: &[u8],
    folder: Option<&Path>,
    go_on: &mut dyn FnMut() -> bool,
) -> Result<Model, Problem> {
    let mut model = Model::default();
    let mut paints = HashMap::new();
    let mut color = 0;
    // Colors of the points, as some scanners write them.
    let mut point_colors: Vec<u32> = Vec::new();
    let mut corners = Vec::new();
    for (index, line) in bytes.split(|byte| *byte == b'\n').enumerate() {
        if index % 200_000 == 0 && !go_on() {
            return Err(Problem::Stopped);
        }
        let Ok(line) = std::str::from_utf8(line) else {
            continue;
        };
        let line = line.trim();
        let (word, rest) = line.split_once([' ', '\t']).unwrap_or((line, ""));
        match word {
            "v" => {
                let mut values = [0.0; 6];
                let mut count = 0;
                for (value, number) in values.iter_mut().zip(rest.split_ascii_whitespace()) {
                    *value = number.parse().map_err(|_| Problem::Broken)?;
                    count += 1;
                }
                if count < 3 {
                    return Err(Problem::Broken);
                }
                model.points.push([values[0], values[1], values[2]]);
                if count == 6 {
                    point_colors.resize(model.points.len() - 1, 0);
                    point_colors.push(color_of([values[3], values[4], values[5]]));
                }
            }
            "f" => {
                corners.clear();
                for corner in rest.split_ascii_whitespace() {
                    let number = corner.split('/').next().unwrap_or_default();
                    let number: i64 = number.parse().map_err(|_| Problem::Broken)?;
                    // Numbers below zero count from the last point.
                    let index = if number < 0 {
                        model.points.len() as i64 + number
                    } else {
                        number - 1
                    };
                    corners.push(u32::try_from(index).map_err(|_| Problem::Broken)?);
                }
                for at in 2..corners.len() {
                    if model.triangles.len() >= MOST_TRIANGLES {
                        return Err(Problem::TooLarge);
                    }
                    model
                        .triangles
                        .push([corners[0], corners[at - 1], corners[at]]);
                    let own = point_colors.get(corners[0] as usize).copied().unwrap_or(0);
                    model.colors.push(if own == 0 { color } else { own });
                }
            }
            "mtllib" => {
                if let Some(folder) = folder {
                    read_paints(folder, rest.trim(), &mut paints);
                }
            }
            "usemtl" => color = paints.get(rest.trim()).copied().unwrap_or(0),
            _ => {}
        }
    }
    Ok(model)
}

fn read_paints(folder: &Path, name: &str, paints: &mut HashMap<String, u32>) {
    // Only a file that lies beside the model.
    if name.is_empty() || name.contains(['/', '\\']) || name == ".." {
        return;
    }
    let path = folder.join(name);
    let is_small =
        std::fs::metadata(&path).is_ok_and(|found| found.is_file() && found.len() < LONGEST);
    let bytes = if is_small {
        std::fs::read(&path).unwrap_or_default()
    } else {
        Vec::new()
    };
    let mut current = String::new();
    for line in String::from_utf8_lossy(&bytes).lines() {
        let line = line.trim();
        if let Some(name) = line.strip_prefix("newmtl ") {
            name.trim().clone_into(&mut current);
        } else if let Some(parts) = line.strip_prefix("Kd ") {
            let parts: Vec<f32> = parts
                .split_ascii_whitespace()
                .filter_map(|part| part.parse().ok())
                .collect();
            if let [red, green, blue] = parts[..] {
                paints.insert(current.clone(), color_of([red, green, blue]));
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::super::tests::yes;
    use super::*;

    #[test]
    fn shapes_and_colors() {
        let folder = tempfile::tempdir().unwrap();
        std::fs::write(
            folder.path().join("a.mtl"),
            "newmtl red one\nKa 0 0 0\nKd 1 0 0\n",
        )
        .unwrap();
        let text = "# x\nmtllib a.mtl\nv 0 0 0\nv 1 0 0\r\nv 1 1 0\nv 0 1 0\nusemtl red one\nf 1/1/1 2//2 3 4\nusemtl none\nf \
                    -4 -3 -2\nv 5 5 5 0 0 1\nf 5 1 2\nl 1 2\n";
        let model = read(text.as_bytes(), Some(folder.path()), &mut yes).unwrap();
        assert_eq!(
            model.triangles,
            [[0, 1, 2], [0, 2, 3], [0, 1, 2], [4, 0, 1]]
        );
        assert_eq!(model.colors, [0xffff_0000, 0xffff_0000, 0, 0xff00_00ff]);
        for broken in ["v 1 2", "v a b c", "f 0 1 2", "f 1 x 2", "f -1 -2 -3"] {
            assert!(read(broken.as_bytes(), None, &mut yes).is_err(), "{broken}");
        }
    }
}
