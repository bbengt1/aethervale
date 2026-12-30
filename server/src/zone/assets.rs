//! Encapsulated live character assets (ADR-0023 §4 item 4).
//!
//! These fields are private to this module. Every change to gold, bag items or
//! equipment advances the in-memory asset_rev, independently of persistence.

use super::BagSlot;
use crate::protocol::{EquipmentLoadout, BAG_CAPACITY};

#[derive(Debug)]
pub(super) struct PlayerAssets {
    gold: u32,
    bag: [Option<BagSlot>; BAG_CAPACITY],
    equipment: EquipmentLoadout,
    asset_rev: u64,
    notified_rev: u64,
}

impl PlayerAssets {
    /// Initial state loaded when a character enters the world.
    pub(super) fn new(
        gold: u32,
        bag: [Option<BagSlot>; BAG_CAPACITY],
        equipment: EquipmentLoadout,
    ) -> Self {
        Self {
            gold,
            bag,
            equipment,
            asset_rev: 0,
            notified_rev: 0,
        }
    }

    pub(super) fn gold(&self) -> u32 {
        self.gold
    }

    pub(super) fn bag(&self) -> &[Option<BagSlot>; BAG_CAPACITY] {
        &self.bag
    }

    pub(super) fn equipment(&self) -> &EquipmentLoadout {
        &self.equipment
    }

    pub(super) fn asset_rev(&self) -> u64 {
        self.asset_rev
    }

    fn bump(&mut self) {
        // A wrapped counter could make an old confirmation appear valid again.
        self.asset_rev = self
            .asset_rev
            .checked_add(1)
            .expect("character asset revision overflow");
    }

    pub(super) fn set_gold(&mut self, gold: u32) {
        if self.gold != gold {
            self.gold = gold;
            self.bump();
        }
    }

    pub(super) fn set_bag(&mut self, bag: [Option<BagSlot>; BAG_CAPACITY]) {
        if self.bag != bag {
            self.bag = bag;
            self.bump();
        }
    }

    pub(super) fn set_equipment(&mut self, equipment: EquipmentLoadout) {
        if self.equipment != equipment {
            self.equipment = equipment;
            self.bump();
        }
    }

    #[cfg(test)]
    pub(super) fn set_bag_slot(&mut self, idx: usize, slot: Option<BagSlot>) {
        if self.bag[idx] != slot {
            self.bag[idx] = slot;
            self.bump();
        }
    }

    pub(super) fn has_unnotified_change(&self) -> bool {
        self.asset_rev != self.notified_rev
    }

    pub(super) fn mark_notified(&mut self) {
        self.notified_rev = self.asset_rev;
    }
}
