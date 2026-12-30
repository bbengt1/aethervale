//! Deterministic Zone 1 terrain height samplers loaded from `protocol/terrain/`.
//!
//! - [`HeightmapTerrain`] mirrors `docs/ADR-0007-terrain3d-and-realistic-world-pipeline.md`
//!   (`protocol/terrain/zone_1_heightmap.{r16,json}`) — active Zone 1 sampler since Milestone 6.
//! - [`AnalyticalTerrain`] mirrors `docs/ADR-0004-shared-terrain-height.md`
//!   (`protocol/terrain/zone_1.json`) — kept for legacy unit tests and fallback.

use serde::Deserialize;

const ZONE_1_SPEC_JSON: &str = include_str!("../../protocol/terrain/zone_1.json");
const ZONE_1_HEIGHTMAP_JSON: &str = include_str!("../../protocol/terrain/zone_1_heightmap.json");
const ZONE_1_HEIGHTMAP_R16: &[u8] = include_bytes!("../../protocol/terrain/zone_1_heightmap.r16");
const ZONE_2_HEIGHTMAP_JSON: &str = include_str!("../../protocol/terrain/zone_2_heightmap.json");
const ZONE_2_HEIGHTMAP_R16: &[u8] = include_bytes!("../../protocol/terrain/zone_2_heightmap.r16");
/// Zone 3 ("Kingsmarket") keeps its heightmap descriptor in the zone file itself.
const ZONE_3_SPEC_JSON: &str = include_str!("../../protocol/terrain/zone_3.json");
const ZONE_3_HEIGHTMAP_R16: &[u8] = include_bytes!("../../protocol/terrain/zone_3_heightmap.r16");

/// Maximum allowed discrepancy (meters) between evaluated heights and `golden_samples`.
#[cfg(test)]
pub const GOLDEN_TOLERANCE_M: f32 = 0.002;

/// Common ground-elevation lookup interface shared by analytical and heightmap terrains.
pub trait TerrainSampler: Send + Sync {
    fn height_at(&self, x: f32, z: f32) -> f32;
}

#[allow(dead_code)]
#[derive(Debug, Clone, Deserialize)]
pub struct TerrainSpec {
    pub schema_version: u32,
    pub zone_id: u32,
    pub name: String,
    pub bounds: Bounds,
    pub water_level: f64,
    pub camp_clearing: CampClearing,
    pub valley_rim: ValleyRim,
    pub waves: Vec<Wave>,
    pub gaussians: Vec<Gaussian>,
    #[serde(default)]
    pub golden_samples: Vec<GoldenSample>,
}

#[allow(dead_code)]
#[derive(Debug, Clone, Deserialize)]
pub struct HeightmapSpec {
    pub schema_version: u32,
    pub zone_id: u32,
    pub name: String,
    pub heightmap_file: String,
    pub heightmap_sha256: String,
    pub format: String,
    pub width: usize,
    pub height: usize,
    pub origin_x: f64,
    pub origin_z: f64,
    pub vertex_spacing: f64,
    pub min_height: f64,
    pub height_scale: f64,
    pub bounds: Bounds,
    pub water_level: f64,
    #[serde(default)]
    pub golden_samples: Vec<GoldenSample>,
}

#[derive(Debug, Clone, Deserialize)]
pub struct Bounds {
    pub min_x: f64,
    pub max_x: f64,
    pub min_z: f64,
    pub max_z: f64,
}

#[derive(Debug, Clone, Deserialize)]
pub struct CampClearing {
    pub center_x: f64,
    pub center_z: f64,
    pub flat_radius: f64,
    pub blend_radius: f64,
}

#[derive(Debug, Clone, Deserialize)]
pub struct ValleyRim {
    pub start_radius: f64,
    pub end_radius: f64,
    pub height: f64,
}

#[derive(Debug, Clone, Deserialize)]
pub struct Wave {
    pub amp: f64,
    pub freq_x: f64,
    pub phase_x: f64,
    pub freq_z: f64,
    pub phase_z: f64,
}

#[derive(Debug, Clone, Deserialize)]
pub struct Gaussian {
    #[allow(dead_code)]
    pub name: String,
    pub cx: f64,
    pub cz: f64,
    pub rx: f64,
    pub rz: f64,
    pub height: f64,
}

#[allow(dead_code)]
#[derive(Debug, Clone, Deserialize)]
pub struct GoldenSample {
    pub label: String,
    pub x: f32,
    pub z: f32,
    pub y: f32,
}

/// Deterministic 16-bit little-endian heightmap terrain sampler (ADR-0007).
#[derive(Debug, Clone)]
pub struct HeightmapTerrain {
    spec: HeightmapSpec,
    samples: Vec<u16>,
}

impl HeightmapTerrain {
    fn from_embedded(spec_json: &str, raw_r16: &[u8], label: &str) -> Self {
        let spec: HeightmapSpec = serde_json::from_str(spec_json)
            .unwrap_or_else(|e| panic!("embedded {label} JSON must be valid: {e}"));
        assert_eq!(
            spec.format, "u16_le",
            "unsupported heightmap format '{}'",
            spec.format
        );
        let expected_bytes = spec
            .width
            .checked_mul(spec.height)
            .and_then(|n| n.checked_mul(2))
            .expect("heightmap dimensions overflow");
        assert_eq!(
            raw_r16.len(),
            expected_bytes,
            "{label} byte length mismatch: expected {expected_bytes}, got {}",
            raw_r16.len()
        );
        let mut samples = Vec::with_capacity(spec.width * spec.height);
        for i in (0..raw_r16.len()).step_by(2) {
            samples.push(u16::from_le_bytes([raw_r16[i], raw_r16[i + 1]]));
        }
        Self { spec, samples }
    }

    /// Load Zone 1's canonical heightmap embedded from `protocol/terrain/zone_1_heightmap.{r16,json}`.
    pub fn zone_1() -> Self {
        Self::from_embedded(
            ZONE_1_HEIGHTMAP_JSON,
            ZONE_1_HEIGHTMAP_R16,
            "zone_1_heightmap",
        )
    }

    /// Load Zone 2's canonical heightmap embedded from `protocol/terrain/zone_2_heightmap.{r16,json}`.
    pub fn zone_2() -> Self {
        Self::from_embedded(
            ZONE_2_HEIGHTMAP_JSON,
            ZONE_2_HEIGHTMAP_R16,
            "zone_2_heightmap",
        )
    }

    /// Load Zone 3's canonical heightmap embedded from `protocol/terrain/zone_3.json` and `zone_3_heightmap.r16`.
    pub fn zone_3() -> Self {
        Self::from_embedded(ZONE_3_SPEC_JSON, ZONE_3_HEIGHTMAP_R16, "zone_3")
    }

    #[allow(dead_code)]
    pub fn spec(&self) -> &HeightmapSpec {
        &self.spec
    }

    #[inline]
    fn decode_texel(&self, ix: usize, iz: usize) -> f64 {
        let raw = self.samples[iz * self.spec.width + ix];
        self.spec.min_height + (f64::from(raw) * self.spec.height_scale)
    }

    /// Evaluate ground elevation `y` (meters) at `(x, z)` using the exact ADR-0007 bilinear formula.
    pub fn height_at(&self, x: f32, z: f32) -> f32 {
        let x = if x.is_finite() { f64::from(x) } else { 0.0 };
        let z = if z.is_finite() { f64::from(z) } else { 0.0 };

        let b = &self.spec.bounds;
        let x = x.clamp(b.min_x, b.max_x);
        let z = z.clamp(b.min_z, b.max_z);

        let max_gx = (self.spec.width - 1) as f64;
        let max_gz = (self.spec.height - 1) as f64;
        let gx = ((x - self.spec.origin_x) / self.spec.vertex_spacing).clamp(0.0, max_gx);
        let gz = ((z - self.spec.origin_z) / self.spec.vertex_spacing).clamp(0.0, max_gz);

        let x0 = gx.floor() as usize;
        let z0 = gz.floor() as usize;
        let x1 = (x0 + 1).min(self.spec.width - 1);
        let z1 = (z0 + 1).min(self.spec.height - 1);
        let tx = gx - (x0 as f64);
        let tz = gz - (z0 as f64);

        let h00 = self.decode_texel(x0, z0);
        let h10 = self.decode_texel(x1, z0);
        let h01 = self.decode_texel(x0, z1);
        let h11 = self.decode_texel(x1, z1);

        let hx0 = h00 + (h10 - h00) * tx;
        let hx1 = h01 + (h11 - h01) * tx;
        (hx0 + (hx1 - hx0) * tz) as f32
    }
}

impl TerrainSampler for HeightmapTerrain {
    fn height_at(&self, x: f32, z: f32) -> f32 {
        HeightmapTerrain::height_at(self, x, z)
    }
}

#[allow(dead_code)]
#[derive(Debug, Clone)]
pub struct AnalyticalTerrain {
    spec: TerrainSpec,
}

#[allow(dead_code)]
impl AnalyticalTerrain {
    /// Load Zone 1's legacy analytical descriptor embedded from `protocol/terrain/zone_1.json`.
    pub fn zone_1() -> Self {
        let spec: TerrainSpec = serde_json::from_str(ZONE_1_SPEC_JSON)
            .expect("embedded protocol/terrain/zone_1.json must be valid JSON");
        Self { spec }
    }

    pub fn spec(&self) -> &TerrainSpec {
        &self.spec
    }

    /// Evaluate ground elevation `y` (meters) at `(x, z)` using the exact ADR-0004 formula.
    pub fn height_at(&self, x: f32, z: f32) -> f32 {
        let b = &self.spec.bounds;
        let x = (x as f64).clamp(b.min_x, b.max_x);
        let z = (z as f64).clamp(b.min_z, b.max_z);

        let mut h_waves = 0.0_f64;
        for w in &self.spec.waves {
            h_waves += w.amp * (w.freq_x * x + w.phase_x).sin() * (w.freq_z * z + w.phase_z).cos();
        }

        let mut h_gaussians = 0.0_f64;
        for g in &self.spec.gaussians {
            let dx = x - g.cx;
            let dz = z - g.cz;
            let exponent = -((dx * dx) / (2.0 * g.rx * g.rx) + (dz * dz) / (2.0 * g.rz * g.rz));
            h_gaussians += g.height * exponent.exp();
        }

        let rim = &self.spec.valley_rim;
        let r_origin = x.hypot(z);
        let h_rim = smoothstep(rim.start_radius, rim.end_radius, r_origin) * rim.height;

        let camp = &self.spec.camp_clearing;
        let r_camp = (x - camp.center_x).hypot(z - camp.center_z);
        let w_camp = smoothstep(camp.flat_radius, camp.blend_radius, r_camp);

        ((h_waves + h_gaussians + h_rim) * w_camp) as f32
    }
}

impl TerrainSampler for AnalyticalTerrain {
    fn height_at(&self, x: f32, z: f32) -> f32 {
        AnalyticalTerrain::height_at(self, x, z)
    }
}

#[allow(dead_code)]
fn smoothstep(edge0: f64, edge1: f64, x: f64) -> f64 {
    if edge1 <= edge0 {
        return if x < edge0 { 0.0 } else { 1.0 };
    }
    let t = ((x - edge0) / (edge1 - edge0)).clamp(0.0, 1.0);
    t * t * (3.0 - 2.0 * t)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn heightmap_zone_1_golden_samples_match_within_2mm() {
        let terrain = HeightmapTerrain::zone_1();
        assert_eq!(terrain.spec().schema_version, 2);
        assert_eq!(terrain.spec().zone_id, 1);
        assert_eq!(terrain.spec().width, 256);
        assert_eq!(terrain.spec().height, 256);
        assert_eq!(
            terrain.spec().golden_samples.len(),
            14,
            "expected 14 golden samples in zone_1_heightmap.json"
        );

        for sample in &terrain.spec().golden_samples {
            let actual = terrain.height_at(sample.x, sample.z);
            let diff = (actual - sample.y).abs();
            assert!(
                diff <= GOLDEN_TOLERANCE_M,
                "heightmap golden sample '{}' at ({}, {}) mismatch: expected {}, got {} (diff={})",
                sample.label,
                sample.x,
                sample.z,
                sample.y,
                actual,
                diff
            );
        }
    }

    #[test]
    fn heightmap_camp_clearing_is_flat_zero() {
        let terrain = HeightmapTerrain::zone_1();
        for (x, z) in [(0.0, 0.0), (8.0, -8.0), (-6.0, 6.0)] {
            let y = terrain.height_at(x, z);
            assert!(
                y.abs() <= 1e-6,
                "expected flat y=0.0 in camp clearing at ({x}, {z}), got {y}"
            );
        }
    }

    #[test]
    fn heightmap_pond_bounds_and_non_finite_safety() {
        let terrain = HeightmapTerrain::zone_1();
        let pond_y = terrain.height_at(-22.0, 8.0);
        assert!(
            f64::from(pond_y) < terrain.spec().water_level,
            "pond center y={pond_y} should be below water_level={}",
            terrain.spec().water_level
        );

        let clamped = terrain.height_at(500.0, -500.0);
        let corner = terrain.height_at(100.0, -100.0);
        assert!(clamped.is_finite());
        assert!((clamped - corner).abs() <= 1e-6);

        let nan_y = terrain.height_at(f32::NAN, f32::INFINITY);
        assert!(nan_y.is_finite());
        assert!((nan_y - terrain.height_at(0.0, 0.0)).abs() <= 1e-6);
    }

    #[test]
    fn zone_1_golden_samples_match_within_2mm() {
        let terrain = AnalyticalTerrain::zone_1();
        assert_eq!(terrain.spec().schema_version, 1);
        assert_eq!(terrain.spec().zone_id, 1);
        assert_eq!(
            terrain.spec().golden_samples.len(),
            12,
            "expected 12 golden samples in zone_1.json"
        );

        for sample in &terrain.spec().golden_samples {
            let actual = terrain.height_at(sample.x, sample.z);
            let diff = (actual - sample.y).abs();
            assert!(
                diff <= GOLDEN_TOLERANCE_M,
                "golden sample '{}' at ({}, {}) mismatch: expected {}, got {} (diff={})",
                sample.label,
                sample.x,
                sample.z,
                sample.y,
                actual,
                diff
            );
        }
    }

    #[test]
    fn camp_clearing_is_flat_zero() {
        let terrain = AnalyticalTerrain::zone_1();
        for (x, z) in [(0.0, 0.0), (8.0, -8.0), (-6.0, 6.0), (11.9, 0.0)] {
            let y = terrain.height_at(x, z);
            assert!(
                y.abs() <= 1e-6,
                "expected flat y=0.0 in camp clearing at ({x}, {z}), got {y}"
            );
        }
    }

    #[test]
    fn pond_center_is_below_water_level_and_bounds_clamp() {
        let terrain = AnalyticalTerrain::zone_1();
        let pond_y = terrain.height_at(-22.0, 8.0);
        assert!(
            (pond_y as f64) < terrain.spec().water_level,
            "pond center y={pond_y} should be below water_level={}",
            terrain.spec().water_level
        );

        let clamped = terrain.height_at(500.0, -500.0);
        let corner = terrain.height_at(100.0, -100.0);
        assert!(clamped.is_finite());
        assert!((clamped - corner).abs() <= 1e-6);
    }

    #[test]
    fn heightmap_zone_2_golden_samples_match_within_2mm() {
        let terrain = HeightmapTerrain::zone_2();
        assert_eq!(terrain.spec().schema_version, 2);
        assert_eq!(terrain.spec().zone_id, 2);
        assert_eq!(terrain.spec().width, 256);
        assert_eq!(terrain.spec().height, 256);
        assert_eq!(
            terrain.spec().golden_samples.len(),
            15,
            "expected 15 golden samples in zone_2_heightmap.json"
        );
        for sample in &terrain.spec().golden_samples {
            let actual = terrain.height_at(sample.x, sample.z);
            let diff = (actual - sample.y).abs();
            assert!(
                diff <= GOLDEN_TOLERANCE_M,
                "zone 2 heightmap golden sample '{}' at ({}, {}) mismatch: expected {}, got {} (diff={})",
                sample.label,
                sample.x,
                sample.z,
                sample.y,
                actual,
                diff
            );
        }
    }
}
