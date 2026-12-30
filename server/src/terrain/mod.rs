//! Deterministic shared terrain height sampling (ADR-0004, ADR-0007).
//!
//! Defines the pluggable `TerrainSampler` trait, the Milestone 6 Terrain3D
//! shared 16-bit heightmap sampler (`HeightmapTerrain`, loaded at compile time
//! from `protocol/terrain/zone_1_heightmap.{r16,json}`), and the legacy
//! Milestone 3 analytical sampler (`AnalyticalTerrain`) retained for unit tests.

use serde::Deserialize;
use std::sync::OnceLock;

/// Embedded Zone 1 legacy analytical terrain descriptor (`protocol/terrain/zone_1.json`).
pub const ZONE_1_TERRAIN_JSON: &str = include_str!("../../../protocol/terrain/zone_1.json");

/// Embedded Zone 1 Terrain3D heightmap metadata (`protocol/terrain/zone_1_heightmap.json`).
pub const ZONE_1_HEIGHTMAP_JSON: &str =
    include_str!("../../../protocol/terrain/zone_1_heightmap.json");

/// Embedded Zone 1 Terrain3D raw 16-bit little-endian heightmap (`protocol/terrain/zone_1_heightmap.r16`).
pub const ZONE_1_HEIGHTMAP_R16: &[u8] =
    include_bytes!("../../../protocol/terrain/zone_1_heightmap.r16");

/// Embedded Zone 2 ("Ashenwood Hollow") heightmap metadata (`protocol/terrain/zone_2_heightmap.json`).
pub const ZONE_2_HEIGHTMAP_JSON: &str =
    include_str!("../../../protocol/terrain/zone_2_heightmap.json");

/// Embedded Zone 2 ("Ashenwood Hollow") raw 16-bit little-endian heightmap (`protocol/terrain/zone_2_heightmap.r16`).
pub const ZONE_2_HEIGHTMAP_R16: &[u8] =
    include_bytes!("../../../protocol/terrain/zone_2_heightmap.r16");

/// Embedded Zone 3 ("Kingsmarket") heightmap descriptor (`protocol/terrain/zone_3.json`).
pub const ZONE_3_HEIGHTMAP_JSON: &str = include_str!("../../../protocol/terrain/zone_3.json");

/// Embedded Zone 3 ("Kingsmarket") raw 16-bit little-endian heightmap (`protocol/terrain/zone_3_heightmap.r16`).
pub const ZONE_3_HEIGHTMAP_R16: &[u8] =
    include_bytes!("../../../protocol/terrain/zone_3_heightmap.r16");

/// Pluggable terrain elevation seam (ADR-0004).
///
/// Milestone 3 uses `AnalyticalTerrain` from `protocol/terrain/zone_1.json`.
/// Future zones (Milestone 4+) can swap in chunked `.r16` heightmaps or
/// NavMesh/collision samplers behind this trait without changing `zone/` or
/// `protocol/`.
pub trait TerrainSampler: Send + Sync {
    /// Returns authoritative ground elevation `y` (meters, Godot Y-up) at `(x, z)`.
    fn height_at(&self, x: f32, z: f32) -> f32;
}

/// Flat `y = 0.0` terrain sampler (handy for unit tests).
#[derive(Debug, Default, Clone, Copy)]
pub struct FlatTerrain;

impl TerrainSampler for FlatTerrain {
    fn height_at(&self, _x: f32, _z: f32) -> f32 {
        0.0
    }
}

#[derive(Debug, Clone, Deserialize)]
pub struct TerrainBounds {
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
pub struct TerrainWave {
    pub amp: f64,
    pub freq_x: f64,
    pub phase_x: f64,
    pub freq_z: f64,
    pub phase_z: f64,
}

#[derive(Debug, Clone, Deserialize)]
pub struct TerrainGaussian {
    pub name: String,
    pub cx: f64,
    pub cz: f64,
    pub rx: f64,
    pub rz: f64,
    pub height: f64,
}

#[derive(Debug, Clone, Deserialize)]
pub struct GoldenSample {
    pub label: String,
    pub x: f64,
    pub z: f64,
    pub y: f64,
}

/// Deserialized representation of `protocol/terrain/zone_1.json`.
#[derive(Debug, Clone, Deserialize)]
pub struct AnalyticalTerrainSpec {
    pub schema_version: u32,
    pub zone_id: u32,
    pub name: String,
    pub bounds: TerrainBounds,
    pub water_level: f64,
    pub camp_clearing: CampClearing,
    pub valley_rim: ValleyRim,
    pub waves: Vec<TerrainWave>,
    pub gaussians: Vec<TerrainGaussian>,
    #[serde(default)]
    pub golden_samples: Vec<GoldenSample>,
}

/// Deterministic analytical heightfield sampler (ADR-0004).
#[derive(Debug, Clone)]
pub struct AnalyticalTerrain {
    spec: AnalyticalTerrainSpec,
}

impl AnalyticalTerrain {
    /// Parses a terrain JSON descriptor into an `AnalyticalTerrain`.
    pub fn from_json_str(json: &str) -> Result<Self, serde_json::Error> {
        let spec: AnalyticalTerrainSpec = serde_json::from_str(json)?;
        Ok(Self { spec })
    }

    /// Loads the embedded Zone 1 ("Aethervale Meadow") terrain spec.
    pub fn from_zone_1_spec() -> Self {
        Self::from_json_str(ZONE_1_TERRAIN_JSON)
            .expect("embedded protocol/terrain/zone_1.json must be valid JSON")
    }

    /// Returns a shared singleton reference to the Zone 1 terrain sampler.
    pub fn zone_1() -> &'static Self {
        static ZONE_1: OnceLock<AnalyticalTerrain> = OnceLock::new();
        ZONE_1.get_or_init(Self::from_zone_1_spec)
    }

    /// Exposes the parsed spec (useful for tests and inspection).
    pub fn spec(&self) -> &AnalyticalTerrainSpec {
        &self.spec
    }

    /// Evaluates the exact ADR-0004 formula in `f64`.
    pub fn height_at_f64(&self, x: f64, z: f64) -> f64 {
        let x = if x.is_finite() {
            x.clamp(self.spec.bounds.min_x, self.spec.bounds.max_x)
        } else {
            0.0
        };
        let z = if z.is_finite() {
            z.clamp(self.spec.bounds.min_z, self.spec.bounds.max_z)
        } else {
            0.0
        };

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

        let r_origin = x.hypot(z);
        let h_rim = smoothstep(
            self.spec.valley_rim.start_radius,
            self.spec.valley_rim.end_radius,
            r_origin,
        ) * self.spec.valley_rim.height;

        let r_camp =
            (x - self.spec.camp_clearing.center_x).hypot(z - self.spec.camp_clearing.center_z);
        let w_camp = smoothstep(
            self.spec.camp_clearing.flat_radius,
            self.spec.camp_clearing.blend_radius,
            r_camp,
        );

        (h_waves + h_gaussians + h_rim) * w_camp
    }
}

impl TerrainSampler for AnalyticalTerrain {
    fn height_at(&self, x: f32, z: f32) -> f32 {
        self.height_at_f64(x as f64, z as f64) as f32
    }
}

#[inline]
fn smoothstep(edge0: f64, edge1: f64, x: f64) -> f64 {
    if edge1 <= edge0 {
        return if x >= edge1 { 1.0 } else { 0.0 };
    }
    let t = ((x - edge0) / (edge1 - edge0)).clamp(0.0, 1.0);
    t * t * (3.0 - 2.0 * t)
}

/// Deserialized representation of `protocol/terrain/zone_1_heightmap.json` (ADR-0007).
#[derive(Debug, Clone, Deserialize)]
pub struct HeightmapTerrainSpec {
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
    pub bounds: TerrainBounds,
    pub water_level: f64,
    #[serde(default)]
    pub golden_samples: Vec<GoldenSample>,
}

/// Deterministic 16-bit bilinear heightmap terrain sampler (ADR-0007).
#[derive(Debug, Clone)]
pub struct HeightmapTerrain {
    spec: HeightmapTerrainSpec,
    samples: Vec<u16>,
}

impl HeightmapTerrain {
    /// Parses a heightmap JSON descriptor and raw `u16_le` `.r16` bytes.
    pub fn from_parts(json: &str, r16_bytes: &[u8]) -> Result<Self, String> {
        let spec: HeightmapTerrainSpec =
            serde_json::from_str(json).map_err(|e| format!("invalid heightmap JSON: {e}"))?;
        if spec.format != "u16_le" {
            return Err(format!(
                "unsupported heightmap format '{}', expected 'u16_le'",
                spec.format
            ));
        }
        if spec.width == 0 || spec.height == 0 {
            return Err("heightmap width and height must be > 0".to_string());
        }
        if !spec.vertex_spacing.is_finite() || spec.vertex_spacing <= 0.0 {
            return Err("heightmap vertex_spacing must be finite and > 0".to_string());
        }
        let expected_cells = spec
            .width
            .checked_mul(spec.height)
            .ok_or_else(|| "heightmap dimensions overflow usize".to_string())?;
        let expected_bytes = expected_cells
            .checked_mul(2)
            .ok_or_else(|| "heightmap byte size overflows usize".to_string())?;
        if r16_bytes.len() != expected_bytes {
            return Err(format!(
                "heightmap byte length mismatch: expected {expected_bytes} bytes ({}x{} u16_le), got {}",
                spec.width,
                spec.height,
                r16_bytes.len()
            ));
        }

        let mut samples = Vec::with_capacity(expected_cells);
        for idx in 0..expected_cells {
            let b = idx * 2;
            samples.push(u16::from_le_bytes([r16_bytes[b], r16_bytes[b + 1]]));
        }

        Ok(Self { spec, samples })
    }

    /// Loads the embedded Zone 1 ("Aethervale Meadow") Terrain3D heightmap.
    pub fn from_zone_1_spec() -> Self {
        Self::from_parts(ZONE_1_HEIGHTMAP_JSON, ZONE_1_HEIGHTMAP_R16)
            .expect("embedded protocol/terrain/zone_1_heightmap.{json,r16} must be valid")
    }

    /// Returns a shared singleton reference to the Zone 1 heightmap terrain sampler.
    pub fn zone_1() -> &'static Self {
        static ZONE_1_HEIGHTMAP: OnceLock<HeightmapTerrain> = OnceLock::new();
        ZONE_1_HEIGHTMAP.get_or_init(Self::from_zone_1_spec)
    }

    /// Loads the embedded Zone 2 ("Ashenwood Hollow") heightmap.
    pub fn from_zone_2_spec() -> Self {
        Self::from_parts(ZONE_2_HEIGHTMAP_JSON, ZONE_2_HEIGHTMAP_R16)
            .expect("embedded protocol/terrain/zone_2_heightmap.{json,r16} must be valid")
    }

    /// Returns a shared singleton reference to the Zone 2 heightmap terrain sampler.
    pub fn zone_2() -> &'static Self {
        static ZONE_2_HEIGHTMAP: OnceLock<HeightmapTerrain> = OnceLock::new();
        ZONE_2_HEIGHTMAP.get_or_init(Self::from_zone_2_spec)
    }

    /// Loads the embedded Zone 3 ("Kingsmarket") heightmap.
    pub fn from_zone_3_spec() -> Self {
        Self::from_parts(ZONE_3_HEIGHTMAP_JSON, ZONE_3_HEIGHTMAP_R16)
            .expect("embedded protocol/terrain/zone_3.{json,r16} must be valid")
    }

    /// Returns a shared singleton reference to the Zone 3 heightmap terrain sampler.
    pub fn zone_3() -> &'static Self {
        static ZONE_3_HEIGHTMAP: OnceLock<HeightmapTerrain> = OnceLock::new();
        ZONE_3_HEIGHTMAP.get_or_init(Self::from_zone_3_spec)
    }

    /// Exposes the parsed heightmap spec.
    pub fn spec(&self) -> &HeightmapTerrainSpec {
        &self.spec
    }

    #[inline]
    fn sample_cell(&self, ix: usize, iz: usize) -> f64 {
        let raw = self.samples[iz * self.spec.width + ix] as f64;
        self.spec.min_height + raw * self.spec.height_scale
    }

    /// Evaluates the exact ADR-0007 bilinear heightmap lookup in `f64`.
    pub fn height_at_f64(&self, x: f64, z: f64) -> f64 {
        // Sample the stored grid, which extends past the core bounds, so the
        // baked corridor halves outside the core (ADR-0023 §8.2) are read.
        let grid_max_x =
            self.spec.origin_x + (self.spec.width - 1) as f64 * self.spec.vertex_spacing;
        let grid_max_z =
            self.spec.origin_z + (self.spec.height - 1) as f64 * self.spec.vertex_spacing;
        let x = if x.is_finite() {
            x.clamp(self.spec.origin_x, grid_max_x)
        } else {
            0.0
        };
        let z = if z.is_finite() {
            z.clamp(self.spec.origin_z, grid_max_z)
        } else {
            0.0
        };

        let max_gx = (self.spec.width - 1) as f64;
        let max_gz = (self.spec.height - 1) as f64;
        let gx = ((x - self.spec.origin_x) / self.spec.vertex_spacing).clamp(0.0, max_gx);
        let gz = ((z - self.spec.origin_z) / self.spec.vertex_spacing).clamp(0.0, max_gz);

        let x0 = gx.floor() as usize;
        let z0 = gz.floor() as usize;
        let x1 = (x0 + 1).min(self.spec.width - 1);
        let z1 = (z0 + 1).min(self.spec.height - 1);
        let tx = gx - x0 as f64;
        let tz = gz - z0 as f64;

        let h00 = self.sample_cell(x0, z0);
        let h10 = self.sample_cell(x1, z0);
        let h01 = self.sample_cell(x0, z1);
        let h11 = self.sample_cell(x1, z1);

        let hx0 = h00 + (h10 - h00) * tx;
        let hx1 = h01 + (h11 - h01) * tx;
        hx0 + (hx1 - hx0) * tz
    }
}

impl TerrainSampler for HeightmapTerrain {
    fn height_at(&self, x: f32, z: f32) -> f32 {
        self.height_at_f64(x as f64, z as f64) as f32
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn zone_1_matches_all_12_golden_samples_within_2mm() {
        let terrain = AnalyticalTerrain::from_zone_1_spec();
        assert_eq!(terrain.spec().zone_id, 1);
        assert_eq!(terrain.spec().golden_samples.len(), 12);

        for sample in &terrain.spec().golden_samples {
            let actual = terrain.height_at(sample.x as f32, sample.z as f32);
            let err = (actual as f64 - sample.y).abs();
            assert!(
                err <= 0.002,
                "golden sample '{}' at ({}, {}) mismatch: expected {}, got {} (err={}m)",
                sample.label,
                sample.x,
                sample.z,
                sample.y,
                actual,
                err
            );
        }
    }

    #[test]
    fn camp_clearing_stays_flat_at_zero() {
        let terrain = AnalyticalTerrain::from_zone_1_spec();
        for (x, z) in [(0.0, 0.0), (8.0, -8.0), (-5.0, 5.0), (11.9, 0.0)] {
            assert_eq!(terrain.height_at(x, z), 0.0, "expected y=0 at ({x}, {z})");
        }
    }

    #[test]
    fn out_of_bounds_clamps_cleanly() {
        let terrain = AnalyticalTerrain::from_zone_1_spec();
        assert_eq!(
            terrain.height_at(500.0, -500.0),
            terrain.height_at(100.0, -100.0)
        );
        assert_eq!(terrain.height_at(f32::NAN, f32::INFINITY), 0.0);
    }

    #[test]
    fn zone_1_heightmap_matches_all_14_golden_samples_within_2mm() {
        let terrain = HeightmapTerrain::from_zone_1_spec();
        assert_eq!(terrain.spec().schema_version, 2);
        assert_eq!(terrain.spec().zone_id, 1);
        assert_eq!(terrain.spec().width, 256);
        assert_eq!(terrain.spec().height, 256);
        assert_eq!(terrain.spec().golden_samples.len(), 14);

        for sample in &terrain.spec().golden_samples {
            let actual = terrain.height_at(sample.x as f32, sample.z as f32);
            let err = (actual as f64 - sample.y).abs();
            assert!(
                err <= 0.002,
                "heightmap golden sample '{}' at ({}, {}) mismatch: expected {}, got {} (err={}m)",
                sample.label,
                sample.x,
                sample.z,
                sample.y,
                actual,
                err
            );
        }
    }

    #[test]
    fn zone_1_heightmap_camp_pond_and_bounds() {
        let terrain = HeightmapTerrain::from_zone_1_spec();
        assert_eq!(terrain.height_at(0.0, 0.0), 0.0);
        assert_eq!(terrain.height_at(8.0, -8.0), 0.0);
        assert!(
            (terrain.height_at(-22.0, 8.0) as f64) < terrain.spec().water_level,
            "pond center must be below water_level"
        );
        // The heightmap grid extends past the core bounds so baked corridor
        // halves can be sampled (ADR-0023 §8.2); beyond the grid it clamps.
        assert_eq!(
            terrain.height_at(500.0, -500.0),
            terrain.height_at(127.0, -128.0)
        );
        assert_eq!(terrain.height_at(f32::NAN, f32::INFINITY), 0.0);
    }

    #[test]
    fn zone_2_heightmap_matches_all_15_golden_samples_within_1mm() {
        let terrain = HeightmapTerrain::from_zone_2_spec();
        assert_eq!(terrain.spec().zone_id, 2);
        assert_eq!(terrain.spec().golden_samples.len(), 15);
        for sample in &terrain.spec().golden_samples {
            let actual = terrain.height_at(sample.x as f32, sample.z as f32);
            let err = (actual as f64 - sample.y).abs();
            assert!(
                err <= 0.001,
                "zone 2 golden sample '{}' at ({}, {}) mismatch: expected {}, got {} (err={}m)",
                sample.label,
                sample.x,
                sample.z,
                sample.y,
                actual,
                err
            );
        }
    }
}
