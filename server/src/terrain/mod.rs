//! Deterministic shared terrain height sampling (ADR-0004).
//!
//! Defines the pluggable `TerrainSampler` trait and the Milestone 3 analytical
//! Zone 1 implementation (`AnalyticalTerrain`), loaded at compile time from
//! `protocol/terrain/zone_1.json` so server, client, and QA evaluate the exact
//! same ground elevation.

use serde::Deserialize;
use std::sync::OnceLock;

/// Embedded Zone 1 terrain descriptor (`protocol/terrain/zone_1.json`).
pub const ZONE_1_TERRAIN_JSON: &str = include_str!("../../../protocol/terrain/zone_1.json");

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

    /// Loads the embedded Zone 1 ("Aethervale Starter Valley") terrain spec.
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
}
