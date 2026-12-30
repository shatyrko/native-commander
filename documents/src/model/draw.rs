//! Draws a model: every triangle in one color that depends on how it lies to the light.

use std::thread;

use super::{Model, Point, cross, dot, less};

/// From where somebody looks, and what is seen.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct View {
    /// Around the upright axis, in radians.
    pub turn: f32,
    /// From above, in radians.
    pub tilt: f32,
    /// 1 shows the whole model.
    pub zoom: f32,
    /// How far the middle is moved, in parts of the smaller side of the picture.
    pub shift: [f32; 2],
    /// For surfaces that have no color of their own, as `0xff_rr_gg_bb`.
    pub color: u32,
    /// Smooth edges, which takes four times as long.
    pub is_fine: bool,
}

/// How far away the eye is, in radii of the model.
const DISTANCE: f32 = 4.0;
/// Where the light comes from: from the left above the eye.
const LIGHT: Point = [-0.45, 0.6, 0.66];
/// Of the color that a surface has if no light falls on it.
const SHADE: f32 = 0.32;
/// More threads than this would only wait for the memory.
const MOST_THREADS: usize = 12;

impl Model {
    /// Draws the model on nothing, row by row, as `0xaa_rr_gg_bb` with colors that are multiplied by their strength.
    pub fn draw(&self, view: &View, pixels: &mut [u32], width: usize) {
        let height = pixels.len() / width.max(1);
        if width == 0 || height == 0 || width > 16_384 || height > 16_384 {
            return;
        }
        if !view.is_fine {
            return self.draw_rough(view, pixels, width);
        }
        let mut large = vec![0; width * height * 4];
        self.draw_rough(view, &mut large, width * 2);
        for (row, line) in pixels.chunks_exact_mut(width).enumerate() {
            let above = &large[row * 2 * width * 2..][..width * 2];
            let below = &large[(row * 2 + 1) * width * 2..][..width * 2];
            for (column, pixel) in line.iter_mut().enumerate() {
                let four = [
                    above[column * 2],
                    above[column * 2 + 1],
                    below[column * 2],
                    below[column * 2 + 1],
                ];
                // Two parts at once: they do not touch each other.
                let sum = |shift: u32| {
                    four.iter()
                        .map(|one| one >> shift & 0x00ff_00ff)
                        .sum::<u32>()
                };
                let even = (sum(0) + 0x0002_0002) >> 2 & 0x00ff_00ff;
                let odd = (sum(8) + 0x0002_0002) >> 2 & 0x00ff_00ff;
                *pixel = odd << 8 | even;
            }
        }
    }

    fn draw_rough(&self, view: &View, pixels: &mut [u32], width: usize) {
        let height = pixels.len() / width;
        pixels.fill(0);
        let axes = axes(view, self.is_z_up);
        let threads = thread::available_parallelism()
            .map_or(4, usize::from)
            .min(MOST_THREADS);
        // The ball around the model just fits at a zoom of 1.
        let small = width.min(height) as f32;
        let fitting =
            small * 0.48 * (DISTANCE * DISTANCE - 1.0).sqrt() * view.zoom.clamp(0.01, 1000.0);
        let middle = [
            width as f32 / 2.0 + view.shift[0] * small,
            height as f32 / 2.0 + view.shift[1] * small,
        ];
        let place = |point: &Point| {
            let from = less(*point, self.center);
            let seen: Point = std::array::from_fn(|axis| dot(axes[axis], from) / self.radius);
            // One part of the distance, which changes evenly on the picture.
            let near = 1.0 / (DISTANCE - seen[2]);
            [
                middle[0] + seen[0] * near * fitting,
                middle[1] - seen[1] * near * fitting,
                near,
            ]
        };
        let mut placed = vec![[0.0; 3]; self.points.len()];
        let step = self.points.len().div_ceil(threads).max(1);
        thread::scope(|scope| {
            for (placed, points) in placed.chunks_mut(step).zip(self.points.chunks(step)) {
                scope.spawn(move || {
                    for (place_of, point) in placed.iter_mut().zip(points) {
                        *place_of = place(point);
                    }
                });
            }
        });
        let light = LIGHT.map(|part| part / dot(LIGHT, LIGHT).sqrt());
        // The light in the directions of the model, so that no triangle has to be turned.
        let light: Point =
            std::array::from_fn(|axis| (0..3).map(|own| axes[own][axis] * light[own]).sum());
        let band = height.div_ceil(threads).max(1);
        thread::scope(|scope| {
            for (index, pixels) in pixels.chunks_mut(band * width).enumerate() {
                let (placed, light) = (&placed, &light);
                scope.spawn(move || {
                    let mut band = Band {
                        top: index * band,
                        width,
                        depth: vec![0.0; pixels.len()],
                        pixels,
                    };
                    self.fill(&mut band, placed, *light, view.color);
                });
            }
        });
    }

    fn fill(&self, band: &mut Band<'_>, placed: &[Point], light: Point, usual: u32) {
        let top = band.top as f32;
        let bottom = top + (band.pixels.len() / band.width) as f32;
        for (index, triangle) in self.triangles.iter().enumerate() {
            let corners = triangle.map(|corner| placed[corner as usize]);
            let low = corners[0][1].min(corners[1][1]).min(corners[2][1]);
            let high = corners[0][1].max(corners[1][1]).max(corners[2][1]);
            if high < top || low > bottom {
                continue;
            }
            let own = triangle.map(|corner| self.points[corner as usize]);
            let up = cross(less(own[1], own[0]), less(own[2], own[0]));
            let length = dot(up, up).sqrt();
            // Many files do not care on which side of a surface somebody looks.
            let bright = if length > 0.0 {
                (dot(up, light) / length).abs()
            } else {
                0.0
            };
            let color = match self.colors.get(index) {
                Some(0) | None => usual,
                Some(own) => *own,
            };
            let share = SHADE + (1.0 - SHADE) * bright;
            let part = |shift: u32| ((color >> shift & 0xff) as f32 * share) as u32;
            band.triangle(
                corners,
                0xff00_0000 | part(16) << 16 | part(8) << 8 | part(0),
            );
        }
    }
}

/// The directions right, up and to the eye, in the numbers of the model.
fn axes(view: &View, is_z_up: bool) -> [Point; 3] {
    let (turn, tilt) = (view.turn.sin_cos(), view.tilt.sin_cos());
    let right = [turn.1, 0.0, -turn.0];
    let eye = [turn.0 * tilt.1, tilt.0, turn.1 * tilt.1];
    let up = cross(eye, right);
    [right, up, eye].map(|[x, y, z]| if is_z_up { [x, -z, y] } else { [x, y, z] })
}

/// Some rows of the picture, which belong to one thread.
struct Band<'a> {
    top: usize,
    width: usize,
    pixels: &'a mut [u32],
    /// How near the thing is that was drawn there. Larger is nearer.
    depth: Vec<f32>,
}

impl Band<'_> {
    fn triangle(&mut self, corners: [Point; 3], color: u32) {
        let rows = self.pixels.len() / self.width;
        let [a, b, c] = corners;
        let area = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
        if area == 0.0 || !area.is_finite() {
            return;
        }
        let edge = |values: [f32; 3], most: usize| {
            let low = values[0].min(values[1]).min(values[2]).floor().max(0.0);
            let high = values[0]
                .max(values[1])
                .max(values[2])
                .ceil()
                .min(most as f32);
            (low as usize, high.max(0.0) as usize)
        };
        let (left, right) = edge([a[0], b[0], c[0]], self.width);
        let (first, last) = edge([a[1], b[1], c[1]], self.top + rows);
        // How much each corner has to say about a point, and how that changes from one to the next.
        let steps = [
            [(b[1] - c[1]) / area, (c[0] - b[0]) / area],
            [(c[1] - a[1]) / area, (a[0] - c[0]) / area],
            [(a[1] - b[1]) / area, (b[0] - a[0]) / area],
        ];
        let from = [b, c, a];
        for row in first.max(self.top)..last {
            let y = row as f32 + 0.5;
            // Where the row is inside of the triangle.
            let (mut start, mut end) = (left as f32, right as f32);
            for (step, corner) in steps.iter().zip(from) {
                let at_zero = step[1] * (y - corner[1]) - step[0] * corner[0];
                let place = -at_zero / step[0] - 0.5;
                if step[0] > 0.0 {
                    start = start.max(place.ceil());
                } else if step[0] < 0.0 {
                    end = end.min(place.floor() + 1.0);
                } else if at_zero < 0.0 {
                    end = start;
                }
            }
            if start >= end {
                continue;
            }
            let (start, end) = (start as usize, end as usize);
            let shares = |x: f32| {
                let share = |index: usize| {
                    let (step, corner): ([f32; 2], Point) = (steps[index], from[index]);
                    step[0] * (x - corner[0]) + step[1] * (y - corner[1])
                };
                share(0) * a[2] + share(1) * b[2] + share(2) * c[2]
            };
            let mut depth = shares(start as f32 + 0.5);
            let deeper = steps[0][0] * a[2] + steps[1][0] * b[2] + steps[2][0] * c[2];
            let line = (row - self.top) * self.width;
            let depths = &mut self.depth[line + start..line + end];
            for (own, pixel) in depths
                .iter_mut()
                .zip(&mut self.pixels[line + start..line + end])
            {
                if depth > *own {
                    *own = depth;
                    *pixel = color;
                }
                depth += deeper;
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const FRONT: View = View {
        turn: 0.0,
        tilt: 0.0,
        zoom: 1.0,
        shift: [0.0; 2],
        color: 0xffff_ffff,
        is_fine: false,
    };

    /// Two squares that look at the eye. The red one is farther away and larger.
    fn two() -> Model {
        let square = |half: f32, z: f32| {
            [
                [-half, -half, z],
                [half, -half, z],
                [half, half, z],
                [-half, half, z],
            ]
        };
        let mut model = Model {
            points: [square(2.0, 0.0), square(1.0, 1.0)].concat(),
            triangles: vec![[4, 5, 6], [4, 6, 7], [0, 1, 2], [0, 2, 3]],
            colors: vec![0xff00_ff00, 0xff00_ff00, 0xffff_0000, 0xffff_0000],
            ..Model::default()
        };
        model.finish().unwrap();
        model
    }

    fn part(color: u32, shift: u32) -> u32 {
        color >> shift & 0xff
    }

    #[test]
    fn what_is_nearer_hides_the_rest() {
        let mut pixels = vec![7; 100 * 100];
        two().draw(&FRONT, &mut pixels, 100);
        let at = |x: usize, y: usize| pixels[y * 100 + x];
        assert!(part(at(50, 50), 8) > 100 && part(at(50, 50), 16) == 0);
        assert!(part(at(22, 50), 16) > 100 && part(at(22, 50), 8) == 0);
        assert_eq!(at(1, 1), 0);
        // No gap between the two halves, and none between the rows of two threads.
        for row in 30..70 {
            assert!(
                (30..70).all(|column| at(column, row) >> 24 == 0xff),
                "{row}"
            );
        }
    }

    #[test]
    fn from_behind_the_other_one_is_seen() {
        let mut pixels = vec![0; 100 * 100];
        let behind = View {
            turn: std::f32::consts::PI,
            ..FRONT
        };
        two().draw(&behind, &mut pixels, 100);
        assert!(part(pixels[5050], 16) > 60 && part(pixels[5050], 8) == 0);
    }

    #[test]
    fn up_is_up() {
        let mut model = Model {
            points: vec![
                [0.0, 0.0, 0.0],
                [1.0, 0.0, 0.0],
                [0.5, 0.0, 9.0],
                [0.5, 0.0, 9.0],
                [0.0, 0.0, 9.0],
                [1.0, 0.0, 9.0],
            ],
            triangles: vec![[0, 1, 2], [3, 4, 5]],
            colors: vec![0xffff_0000, 0],
            is_z_up: true,
            ..Model::default()
        };
        // Something at the foot that is wide.
        model.points.push([5.0, 0.0, 0.0]);
        model.triangles.push([0, 6, 2]);
        model.colors.push(0);
        model.finish().unwrap();
        let mut pixels = vec![0; 100 * 100];
        model.draw(&FRONT, &mut pixels, 100);
        let filled = |rows: std::ops::Range<usize>| {
            pixels[rows.start * 100..rows.end * 100]
                .iter()
                .filter(|one| **one != 0)
                .count()
        };
        assert!(filled(50..100) > filled(0..50) * 2);
    }

    #[test]
    fn edges_become_smooth() {
        let fine = View {
            turn: 0.4,
            tilt: 0.3,
            is_fine: true,
            ..FRONT
        };
        let mut pixels = vec![0; 60 * 40];
        two().draw(&fine, &mut pixels, 60);
        assert!(
            pixels
                .iter()
                .any(|pixel| (1..0xff).contains(&(pixel >> 24)))
        );
        // Colors never are stronger than what they cover.
        for pixel in &pixels {
            let alpha = pixel >> 24;
            assert!(
                [16, 8, 0].iter().all(|shift| part(*pixel, *shift) <= alpha),
                "{pixel:x}"
            );
        }
        for view in [
            View { zoom: 1e9, ..fine },
            View {
                shift: [f32::NAN, 1e30],
                ..fine
            },
        ] {
            two().draw(&view, &mut pixels, 60);
        }
        two().draw(&fine, &mut [], 60);
        two().draw(&fine, &mut pixels, 0);
    }
}
