//! glTF: a scene with parts, each at its place. In a `.glb` everything is in one file, in a `.gltf` the numbers can lie
//! beside it. Pictures on the surfaces are not shown, only their colors.

use std::path::Path;

use serde_json::Value;

use super::{MOST_TRIANGLES, Model, Point, color_of};
use crate::Problem;
use crate::base64;

type Matrix = [[f32; 4]; 4];

const STILL: Matrix = [
    [1.0, 0.0, 0.0, 0.0],
    [0.0, 1.0, 0.0, 0.0],
    [0.0, 0.0, 1.0, 0.0],
    [0.0, 0.0, 0.0, 1.0],
];
/// Parts inside of parts. A damaged file may lead in a circle.
const DEEPEST: usize = 64;

pub(super) fn read(
    bytes: Vec<u8>,
    folder: Option<&Path>,
    go_on: &mut dyn FnMut() -> bool,
) -> Result<Model, Problem> {
    let (json, packed) = if bytes.starts_with(b"glTF") {
        let (json, rest) =
            chunk(bytes.get(12..).unwrap_or_default(), *b"JSON").ok_or(Problem::Broken)?;
        let packed = chunk(rest, *b"BIN\0").map(|(bytes, _)| bytes.to_vec());
        (json.to_vec(), packed)
    } else {
        (bytes, None)
    };
    let json: Value = serde_json::from_slice(&json).map_err(|_| Problem::Broken)?;
    // Numbers that were squeezed in a special way need a library of their own.
    let squeezed = ["KHR_draco_mesh_compression", "EXT_meshopt_compression"];
    let is_squeezed = |name: &Value| name.as_str().is_some_and(|name| squeezed.contains(&name));
    if list(&json, "extensionsRequired").iter().any(is_squeezed) {
        return Err(Problem::Unknown);
    }
    let mut buffers = Vec::new();
    for buffer in list(&json, "buffers") {
        buffers.push(match buffer.get("uri").and_then(Value::as_str) {
            None if buffers.is_empty() => packed.clone().unwrap_or_default(),
            None => Vec::new(),
            Some(uri) => fetched(uri, folder).ok_or(Problem::Broken)?,
        });
    }
    let mut scene = Scene {
        json: &json,
        buffers,
        model: Model::default(),
        go_on,
    };
    let index = json.get("scene").and_then(Value::as_u64).unwrap_or(0);
    let roots = list(&json, "scenes")
        .get(index as usize)
        .map(|scene| list(scene, "nodes"));
    match roots {
        Some(roots) => {
            for node in roots.iter().filter_map(Value::as_u64) {
                scene.node(node, &STILL, 0)?;
            }
        }
        // Only parts, and nobody says where.
        None => {
            for mesh in 0..list(&json, "meshes").len() {
                scene.mesh(mesh as u64, &STILL)?;
            }
        }
    }
    Ok(scene.model)
}

fn chunk(bytes: &[u8], kind: [u8; 4]) -> Option<(&[u8], &[u8])> {
    let length = u32::from_le_bytes(bytes.get(..4)?.try_into().ok()?) as usize;
    (bytes.get(4..8)? == kind).then_some(())?;
    Some((bytes.get(8..8 + length)?, &bytes[8 + length..]))
}

fn list<'a>(value: &'a Value, name: &str) -> &'a [Value] {
    value
        .get(name)
        .and_then(Value::as_array)
        .map_or(&[], Vec::as_slice)
}

fn fetched(uri: &str, folder: Option<&Path>) -> Option<Vec<u8>> {
    if let Some(data) = uri.strip_prefix("data:") {
        return Some(base64::decode(data.split_once(";base64,")?.1.as_bytes()));
    }
    // Only a file that lies beside the model, and nothing from the network.
    if uri.contains(['/', '\\', ':']) || uri == ".." {
        return None;
    }
    let path = folder?.join(uri.replace("%20", " "));
    let found = std::fs::metadata(&path).ok()?;
    (found.is_file() && found.len() <= super::LONGEST).then_some(())?;
    std::fs::read(path).ok()
}

fn numbers<const N: usize>(value: Option<&Value>) -> Option<[f32; N]> {
    let list = value?.as_array().filter(|list| list.len() == N)?;
    let mut all = [0.0; N];
    for (own, value) in all.iter_mut().zip(list) {
        *own = value.as_f64()? as f32;
    }
    Some(all)
}

/// Columns, as the file has them.
fn times(one: &Matrix, two: &Matrix) -> Matrix {
    std::array::from_fn(|column| {
        std::array::from_fn(|row| (0..4).map(|at| one[at][row] * two[column][at]).sum())
    })
}

fn moved(matrix: &Matrix, point: Point) -> Point {
    std::array::from_fn(|row| {
        matrix[0][row] * point[0]
            + matrix[1][row] * point[1]
            + matrix[2][row] * point[2]
            + matrix[3][row]
    })
}

fn place_of(node: &Value) -> Matrix {
    if let Some(all) = numbers::<16>(node.get("matrix")) {
        return std::array::from_fn(|column| std::array::from_fn(|row| all[column * 4 + row]));
    }
    let [x, y, z, w] = numbers(node.get("rotation")).unwrap_or([0.0, 0.0, 0.0, 1.0]);
    let scale = numbers(node.get("scale")).unwrap_or([1.0; 3]);
    let shift = numbers(node.get("translation")).unwrap_or([0.0; 3]);
    let turned = [
        [
            1.0 - 2.0 * (y * y + z * z),
            2.0 * (x * y + z * w),
            2.0 * (x * z - y * w),
        ],
        [
            2.0 * (x * y - z * w),
            1.0 - 2.0 * (x * x + z * z),
            2.0 * (y * z + x * w),
        ],
        [
            2.0 * (x * z + y * w),
            2.0 * (y * z - x * w),
            1.0 - 2.0 * (x * x + y * y),
        ],
    ];
    let mut place = STILL;
    for (column, size) in scale.iter().enumerate() {
        for row in 0..3 {
            place[column][row] = turned[column][row] * size;
        }
    }
    place[3][..3].copy_from_slice(&shift);
    place
}

struct Scene<'a> {
    json: &'a Value,
    buffers: Vec<Vec<u8>>,
    model: Model,
    go_on: &'a mut dyn FnMut() -> bool,
}

/// Rows of numbers in a buffer.
struct Rows<'a> {
    bytes: &'a [u8],
    step: usize,
    count: usize,
    kind: u64,
    width: usize,
}

impl Rows<'_> {
    /// One number. Whole numbers stand for parts of 1 if `is_share`.
    fn number(&self, row: usize, column: usize, is_share: bool) -> Option<f32> {
        let at = row * self.step;
        let part = |size: usize| self.bytes.get(at + column * size..at + (column + 1) * size);
        let share = |value: u32, most: u32| {
            if is_share {
                value as f32 / most as f32
            } else {
                value as f32
            }
        };
        match self.kind {
            5121 => Some(share(u32::from(part(1)?[0]), 255)),
            5123 => Some(share(
                u32::from(u16::from_le_bytes(part(2)?.try_into().ok()?)),
                65_535,
            )),
            5126 => Some(f32::from_le_bytes(part(4)?.try_into().ok()?)),
            _ => None,
        }
    }

    fn index(&self, row: usize) -> Option<u32> {
        let at = row * self.step;
        match self.kind {
            5121 => Some(u32::from(*self.bytes.get(at)?)),
            5123 => Some(u32::from(u16::from_le_bytes(
                self.bytes.get(at..at + 2)?.try_into().ok()?,
            ))),
            5125 => Some(u32::from_le_bytes(
                self.bytes.get(at..at + 4)?.try_into().ok()?,
            )),
            _ => None,
        }
    }
}

impl Scene<'_> {
    fn node(&mut self, index: u64, around: &Matrix, depth: usize) -> Result<(), Problem> {
        let json = self.json;
        let Some(node) = list(json, "nodes")
            .get(index as usize)
            .filter(|_| depth < DEEPEST)
        else {
            return Err(Problem::Broken);
        };
        let place = times(around, &place_of(node));
        if let Some(mesh) = node.get("mesh").and_then(Value::as_u64) {
            self.mesh(mesh, &place)?;
        }
        for child in list(node, "children").iter().filter_map(Value::as_u64) {
            self.node(child, &place, depth + 1)?;
        }
        Ok(())
    }

    fn rows(&self, index: &Value) -> Option<Rows<'_>> {
        let accessor = list(self.json, "accessors").get(index.as_u64()? as usize)?;
        let view = accessor.get("bufferView")?.as_u64()? as usize;
        let view = list(self.json, "bufferViews").get(view)?;
        let number = |value: &Value, name: &str| {
            value.get(name).and_then(Value::as_u64).unwrap_or(0) as usize
        };
        let buffer = self.buffers.get(number(view, "buffer"))?;
        let start = number(view, "byteOffset");
        let bytes = buffer.get(start..start.checked_add(number(view, "byteLength"))?)?;
        let kind = accessor.get("componentType")?.as_u64()?;
        let width = match accessor.get("type")?.as_str()? {
            "SCALAR" => 1,
            "VEC2" => 2,
            "VEC3" => 3,
            "VEC4" => 4,
            _ => return None,
        };
        let own = width
            * match kind {
                5120 | 5121 => 1,
                5122 | 5123 => 2,
                _ => 4,
            };
        let step = match number(view, "byteStride") {
            0 => own,
            step => step,
        };
        Some(Rows {
            bytes: bytes.get(number(accessor, "byteOffset")..)?,
            step,
            count: number(accessor, "count"),
            kind,
            width,
        })
    }

    fn mesh(&mut self, index: u64, place: &Matrix) -> Result<(), Problem> {
        let Some(mesh) = list(self.json, "meshes").get(index as usize) else {
            return Err(Problem::Broken);
        };
        for primitive in list(mesh, "primitives") {
            if !(self.go_on)() {
                return Err(Problem::Stopped);
            }
            let mode = primitive.get("mode").and_then(Value::as_u64).unwrap_or(4);
            // Points and lines have no surface.
            if (4..=6).contains(&mode) {
                self.primitive(primitive, mode, place)?;
            }
        }
        Ok(())
    }

    fn primitive(&mut self, primitive: &Value, mode: u64, place: &Matrix) -> Result<(), Problem> {
        let attributes = primitive.get("attributes").ok_or(Problem::Broken)?;
        let rows = attributes
            .get("POSITION")
            .and_then(|index| self.rows(index))
            .ok_or(Problem::Broken)?;
        let first = self.model.points.len();
        let count = rows.count.min(rows.bytes.len() / rows.step.max(1) + 1);
        if rows.width != 3 || first + count > MOST_TRIANGLES * 3 {
            return Err(Problem::TooLarge);
        }
        let mut points = Vec::with_capacity(count);
        for row in 0..count {
            let number = |column| rows.number(row, column, true).ok_or(Problem::Broken);
            points.push(moved(place, [number(0)?, number(1)?, number(2)?]));
        }
        let indices: Vec<u32> = match primitive.get("indices") {
            Some(index) => {
                let rows = self.rows(index).ok_or(Problem::Broken)?;
                let count = rows.count.min(rows.bytes.len());
                (0..count)
                    .map(|row| rows.index(row))
                    .collect::<Option<_>>()
                    .ok_or(Problem::Broken)?
            }
            None => (0..count as u32).collect(),
        };
        let material = primitive.get("material").and_then(Value::as_u64);
        let material = material.and_then(|index| list(self.json, "materials").get(index as usize));
        let paint = material.and_then(|material| material.get("pbrMetallicRoughness"));
        let base = paint.and_then(|paint| numbers::<4>(paint.get("baseColorFactor")));
        let colors = attributes
            .get("COLOR_0")
            .and_then(|index| self.rows(index))
            .filter(|rows| rows.width >= 3);
        let color = |corner: u32| {
            // The file counts light, and a screen counts what an eye sees.
            let seen = |value: f32| value.clamp(0.0, 1.0).powf(1.0 / 2.2);
            let own = colors.as_ref().and_then(|rows| {
                let part = |column| rows.number(corner as usize, column, true);
                Some([part(0)?, part(1)?, part(2)?])
            });
            match (own, base) {
                (None, None) => 0,
                (own, base) => {
                    let (own, base) = (own.unwrap_or([1.0; 3]), base.unwrap_or([1.0; 4]));
                    color_of(std::array::from_fn(|part| seen(own[part] * base[part])))
                }
            }
        };
        let mut triangles = Vec::with_capacity(indices.len() / 3);
        match mode {
            4 => triangles.extend(
                indices
                    .chunks_exact(3)
                    .map(|three| [three[0], three[1], three[2]]),
            ),
            5 => triangles.extend(indices.windows(3).enumerate().map(|(at, three)| {
                if at % 2 == 0 {
                    [three[0], three[1], three[2]]
                } else {
                    [three[1], three[0], three[2]]
                }
            })),
            _ => triangles.extend(
                indices
                    .windows(2)
                    .skip(1)
                    .map(|two| [indices[0], two[0], two[1]]),
            ),
        }
        if self.model.triangles.len() + triangles.len() > MOST_TRIANGLES {
            return Err(Problem::TooLarge);
        }
        let colors: Vec<u32> = triangles
            .iter()
            .map(|triangle| color(triangle[0]))
            .collect();
        let first = first as u32;
        let shifted = triangles
            .iter()
            .map(|triangle| triangle.map(|index| index.saturating_add(first)));
        self.model.triangles.extend(shifted);
        self.model.colors.extend(colors);
        self.model.points.extend(points);
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::super::tests::yes;
    use super::*;

    fn encoded(bytes: &[u8]) -> String {
        let letters = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        let letter = |bits: u32| letters[(bits & 63) as usize] as char;
        let group = |three: &[u8]| {
            let bits = three
                .iter()
                .fold(0, |all, byte| all << 8 | u32::from(*byte));
            [bits >> 18, bits >> 12, bits >> 6, bits].map(letter)
        };
        bytes.chunks_exact(3).flat_map(group).collect()
    }

    /// One triangle, whose numbers stand in the text itself.
    fn text(node: &str) -> String {
        let mut bytes: Vec<u8> = [0_f32, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0]
            .iter()
            .flat_map(|one| one.to_le_bytes())
            .collect();
        bytes.extend([0, 1, 2]);
        format!(
            "{{\"scene\":0,\"scenes\":[{{\"nodes\":[0]}}],\"nodes\":[{{\"children\":[1],\"scale\":[2,2,2]}},{node}],\"meshes\":[{{\
             \"primitives\":[{{\"attributes\":{{\"POSITION\":0}},\"indices\":1,\"material\":0}}]}}],\"materials\":[{{\"pbrMetallicRoughness\
             \":{{\"baseColorFactor\":[1,0,0,1]}}}}],\"accessors\":[{{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"}},\
             {{\"bufferView\":0,\"byteOffset\":36,\"componentType\":5121,\"count\":3,\"type\":\"SCALAR\"}}],\"bufferViews\":[{{\"buffer\":0,\
             \"byteLength\":39}}],\"buffers\":[{{\"byteLength\":39,\"uri\":\"data:application/octet-stream;base64,{}\"}}]}}",
            encoded(&bytes)
        )
    }

    #[test]
    fn parts_stand_at_their_places() {
        let half = std::f32::consts::FRAC_1_SQRT_2;
        let json = text(&format!(
            "{{\"mesh\":0,\"translation\":[0,0,5],\"rotation\":[0,0,{half},{half}]}}"
        ));
        let model = read(json.into_bytes(), None, &mut yes).unwrap();
        assert_eq!(
            (model.triangles.as_slice(), model.colors.as_slice()),
            ([[0, 1, 2]].as_slice(), [0xffff_0000].as_slice())
        );
        let wanted = [[0.0, 0.0, 10.0], [0.0, 2.0, 10.0], [-2.0, 0.0, 10.0]];
        for (point, wanted) in model.points.iter().zip(wanted) {
            assert!(less_than(point, wanted), "{point:?} {wanted:?}");
        }
    }

    fn less_than(point: &Point, wanted: Point) -> bool {
        point
            .iter()
            .zip(wanted)
            .all(|(one, two)| (one - two).abs() < 1e-5)
    }

    #[test]
    fn everything_in_one_file() {
        let mut json = text("{\"mesh\":0}").into_bytes();
        json.resize(json.len().next_multiple_of(4), b' ');
        let mut glb = b"glTF\x02\0\0\0\0\0\0\0".to_vec();
        glb.extend((json.len() as u32).to_le_bytes());
        glb.extend(b"JSON");
        glb.extend(&json);
        assert_eq!(
            read(glb.clone(), None, &mut yes).unwrap().points[1],
            [2.0, 0.0, 0.0]
        );
        for length in (0..glb.len()).step_by(7) {
            assert!(read(glb[..length].to_vec(), None, &mut yes).is_err());
        }
    }

    #[test]
    fn what_is_wrong_ends() {
        let circle = text("{\"children\":[1]}");
        assert!(matches!(
            read(circle.into_bytes(), None, &mut yes),
            Err(Problem::Broken)
        ));
        let squeezed = b"{\"extensionsRequired\":[\"KHR_draco_mesh_compression\"]}".to_vec();
        assert!(matches!(
            read(squeezed, None, &mut yes),
            Err(Problem::Unknown)
        ));
        assert_eq!(fetched("../../secret", Some(Path::new("/"))), None);
        assert_eq!(fetched("https://a.b/c.bin", Some(Path::new("/"))), None);
    }
}
