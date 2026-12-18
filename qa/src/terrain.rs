//! Deterministic Zone 1 terrain height sampler loaded from `protocol/terrain/zone_1.json`.
//!
//! Mirrors `docs/ADR-0004-shared-terrain-height.md` so the black-box QA harness can verify
//! authoritative `Position.y` values reported by `aethervale-server` against the shared spec.

use serde::Deserialize;

const ZONE_1_SPEC_JSON: &str = include_str!("../../protocol/terrain/zone_1.json");

/// Maximum allowed discrepancy (meters) between evaluated heights and `golden_samples`.
#[cfg(test)]
pub const GOLDEN_TOLERANCE_M: f32 = 0.002;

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

#[derive(Debug, Clone)]
pub struct AnalyticalTerrain {
    spec: TerrainSpec,
}

impl AnalyticalTerrain {
    /// Load Zone 1's canonical descriptor embedded from `protocol/terrain/zone_1.json`.
    pub fn zone_1() -> Self {
        let spec: TerrainSpec = serde_json::from_str(ZONE_1_SPEC_JSON)
            .expect("embedded protocol/terrain/zone_1.json must be valid JSON");
        Self { spec }
    }

    #[allow(dead_code)]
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
}
