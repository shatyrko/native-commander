//! Things in three dimensions: STL, OBJ and glTF. They are read into triangles and drawn without a graphics chip.

mod draw;
mod gltf;
mod obj;
mod stl;

use std::path::Path;

pub use draw::View;

use crate::Problem;

/// Nobody can turn a model with more triangles than this.
const MOST_TRIANGLES: usize = 8_000_000;
/// Larger files are not read.
const LONGEST: u64 = 1 << 30;

type Point = [f32; 3];

/// Something that can be looked at from all sides.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Model {
    points: Vec<Point>,
    triangles: Vec<[u32; 3]>,
    /// One for each triangle, as `0xff_rr_gg_bb`; 0 if it has none of its own. Empty if no triangle has one.
    colors: Vec<u32>,
    center: Point,
    /// From the center to the farthest point.
    radius: f32,
    size: Point,
    /// Whether the third number is the height, as in files for printers, and not the second one.
    is_z_up: bool,
}

/// Whether a file with this name can be a model.
#[must_use]
pub fn is_model(path: &Path) -> bool {
    ending(path).is_some_and(|ending| ["stl", "obj", "glb", "gltf"].contains(&ending.as_str()))
}

fn ending(path: &Path) -> Option<String> {
    Some(path.extension()?.to_str()?.to_ascii_lowercase())
}

impl Model {
    /// Reads a model. `go_on` is asked now and then.
    ///
    /// # Errors
    /// If the file cannot be read, is no model, or has nothing to see in it.
    pub fn open(path: &Path, go_on: &mut dyn FnMut() -> bool) -> Result<Self, Problem> {
        let length = std::fs::metadata(path).map_err(Problem::System)?.len();
        if length > LONGEST {
            return Err(Problem::TooLarge);
        }
        let ending = ending(path).unwrap_or_default();
        let bytes = std::fs::read(path).map_err(Problem::System)?;
        let mut model = match ending.as_str() {
            "stl" => stl::read(&bytes, go_on),
            "obj" => obj::read(&bytes, path.parent(), go_on),
            "glb" | "gltf" => gltf::read(bytes, path.parent(), go_on),
            _ => Err(Problem::Unknown),
        }?;
        model.finish()?;
        Ok(model)
    }

    /// How many triangles there are.
    #[must_use]
    pub fn triangles(&self) -> usize {
        self.triangles.len()
    }

    /// The width, the height and the depth, in whatever the file counts.
    #[must_use]
    pub fn size(&self) -> [f32; 3] {
        self.size
    }

    /// Leaves out what cannot be drawn, and measures the rest.
    fn finish(&mut self) -> Result<(), Problem> {
        let points = &self.points;
        let is_good = |triangle: &[u32; 3]| {
            triangle.iter().all(|index| {
                let point = points.get(*index as usize);
                // Numbers beyond that would become endless while drawing.
                point.is_some_and(|point| point.iter().all(|value| value.abs() < 1e15))
            })
        };
        if self.colors.iter().all(|color| *color == 0) {
            self.colors.clear();
        }
        let good: Vec<bool> = self.triangles.iter().map(is_good).collect();
        let mut keeps = good.iter();
        self.triangles.retain(|_| *keeps.next().unwrap_or(&false));
        let mut keeps = good.iter();
        self.colors.retain(|_| *keeps.next().unwrap_or(&false));
        if self.triangles.is_empty() {
            return Err(Problem::Broken);
        }
        let (mut low, mut high) = ([f32::MAX; 3], [f32::MIN; 3]);
        for index in self.triangles.iter().flatten() {
            let point = self.points[*index as usize];
            for axis in 0..3 {
                low[axis] = low[axis].min(point[axis]);
                high[axis] = high[axis].max(point[axis]);
            }
        }
        self.center = std::array::from_fn(|axis| f32::midpoint(low[axis], high[axis]));
        self.size = std::array::from_fn(|axis| high[axis] - low[axis]);
        let far = |point: &Point| {
            let from = less(*point, self.center);
            dot(from, from)
        };
        let farthest = self
            .triangles
            .iter()
            .flatten()
            .map(|index| far(&self.points[*index as usize]));
        self.radius = farthest.fold(0.0, f32::max).sqrt();
        if self.radius <= 0.0 || !self.radius.is_finite() {
            return Err(Problem::Broken);
        }
        Ok(())
    }
}

fn less(one: Point, two: Point) -> Point {
    [one[0] - two[0], one[1] - two[1], one[2] - two[2]]
}

fn dot(one: Point, two: Point) -> f32 {
    one[0] * two[0] + one[1] * two[1] + one[2] * two[2]
}

fn cross(one: Point, two: Point) -> Point {
    [
        one[1] * two[2] - one[2] * two[1],
        one[2] * two[0] - one[0] * two[2],
        one[0] * two[1] - one[1] * two[0],
    ]
}

/// A color of its own, from parts between 0 and 1.
fn color_of(parts: [f32; 3]) -> u32 {
    let part = |value: f32| (value.clamp(0.0, 1.0) * 255.0).round() as u32;
    0xff00_0000 | part(parts[0]) << 16 | part(parts[1]) << 8 | part(parts[2])
}

#[cfg(test)]
mod tests {
    use super::*;

    pub(super) fn yes() -> bool {
        true
    }

    #[test]
    fn what_cannot_be_drawn_is_left_out() {
        let mut model = Model {
            points: vec![[0.0; 3], [2.0, 0.0, 0.0], [0.0, 4.0, 0.0], [f32::NAN; 3]],
            triangles: vec![[0, 1, 9], [0, 1, 2], [0, 1, 3]],
            colors: vec![1, 2, 3],
            ..Model::default()
        };
        model.finish().unwrap();
        assert_eq!(
            (model.triangles.as_slice(), model.colors.as_slice()),
            ([[0, 1, 2]].as_slice(), [2].as_slice())
        );
        assert_eq!(
            (model.size, model.center),
            ([2.0, 4.0, 0.0], [1.0, 2.0, 0.0])
        );
        model.triangles.clear();
        assert!(model.finish().is_err());
        assert_eq!(color_of([1.0, 0.5, -3.0]), 0xffff_8000);
    }

    #[test]
    fn names_of_models() {
        assert!(is_model("a.STL".as_ref()) && is_model("b/c.glb".as_ref()));
        assert!(!is_model("stl".as_ref()) && !is_model("a.object".as_ref()));
    }
}
