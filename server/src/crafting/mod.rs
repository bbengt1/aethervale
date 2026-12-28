//! Authoritative Milestone 18 crafting recipe catalog (`ADR-0019`, Protocol v9).
//!
//! Turns Milestone 17's harvested reagents (`silverleaf_herb`, `ashen_cap_mushroom`,
//! `iron_ore`) into usable potions, elixirs, and forged weapons/armor at Alchemy
//! Tables and Blacksmith Forges in Zone 1 and Zone 2.

use crate::protocol::{CraftIngredientDef, CraftRecipeDef, STATION_ALCHEMY, STATION_BLACKSMITHING};

/// Static definition of a single ingredient in a crafting recipe.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct StaticCraftIngredient {
    pub item_id: &'static str,
    pub quantity: u32,
}

/// Static definition of one authoritative crafting recipe.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct StaticCraftRecipe {
    pub recipe_id: &'static str,
    pub name: &'static str,
    pub station_kind: &'static str,
    pub ingredients: &'static [StaticCraftIngredient],
    pub output_item_id: &'static str,
    pub output_quantity: u32,
}

impl StaticCraftRecipe {
    /// Converts this static recipe into a wire `CraftRecipeDef`.
    pub fn to_wire(&self) -> CraftRecipeDef {
        CraftRecipeDef {
            recipe_id: self.recipe_id.to_string(),
            name: self.name.to_string(),
            station_kind: self.station_kind.to_string(),
            ingredients: self
                .ingredients
                .iter()
                .map(|i| CraftIngredientDef {
                    item_id: i.item_id.to_string(),
                    quantity: i.quantity,
                })
                .collect(),
            output_item_id: self.output_item_id.to_string(),
            output_quantity: self.output_quantity,
        }
    }
}

/// Canonical 8-recipe Milestone 18 starter crafting catalog (`ADR-0019`).
pub const CRAFT_RECIPES: &[StaticCraftRecipe] = &[
    // --- Alchemy (4 recipes) ---
    StaticCraftRecipe {
        recipe_id: "craft_minor_healing_potion",
        name: "Minor Healing Potion",
        station_kind: STATION_ALCHEMY,
        ingredients: &[StaticCraftIngredient {
            item_id: "silverleaf_herb",
            quantity: 2,
        }],
        output_item_id: "minor_healing_potion",
        output_quantity: 2,
    },
    StaticCraftRecipe {
        recipe_id: "craft_greater_healing_potion",
        name: "Greater Healing Potion",
        station_kind: STATION_ALCHEMY,
        ingredients: &[
            StaticCraftIngredient {
                item_id: "silverleaf_herb",
                quantity: 2,
            },
            StaticCraftIngredient {
                item_id: "ashen_cap_mushroom",
                quantity: 1,
            },
        ],
        output_item_id: "greater_healing_potion",
        output_quantity: 2,
    },
    StaticCraftRecipe {
        recipe_id: "craft_ashen_mana_elixir",
        name: "Ashen Mana Elixir",
        station_kind: STATION_ALCHEMY,
        ingredients: &[StaticCraftIngredient {
            item_id: "ashen_cap_mushroom",
            quantity: 2,
        }],
        output_item_id: "ashen_mana_elixir",
        output_quantity: 2,
    },
    StaticCraftRecipe {
        recipe_id: "craft_silverleaf_salve",
        name: "Silverleaf Salve",
        station_kind: STATION_ALCHEMY,
        ingredients: &[StaticCraftIngredient {
            item_id: "silverleaf_herb",
            quantity: 3,
        }],
        output_item_id: "silverleaf_salve",
        output_quantity: 1,
    },
    // --- Blacksmithing (4 recipes) ---
    StaticCraftRecipe {
        recipe_id: "craft_forged_iron_blade",
        name: "Forged Iron Blade",
        station_kind: STATION_BLACKSMITHING,
        ingredients: &[StaticCraftIngredient {
            item_id: "iron_ore",
            quantity: 3,
        }],
        output_item_id: "forged_iron_blade",
        output_quantity: 1,
    },
    StaticCraftRecipe {
        recipe_id: "craft_forged_iron_helm",
        name: "Forged Iron Helm",
        station_kind: STATION_BLACKSMITHING,
        ingredients: &[StaticCraftIngredient {
            item_id: "iron_ore",
            quantity: 3,
        }],
        output_item_id: "forged_iron_helm",
        output_quantity: 1,
    },
    StaticCraftRecipe {
        recipe_id: "craft_forged_iron_chestplate",
        name: "Forged Iron Chestplate",
        station_kind: STATION_BLACKSMITHING,
        ingredients: &[StaticCraftIngredient {
            item_id: "iron_ore",
            quantity: 4,
        }],
        output_item_id: "forged_iron_chestplate",
        output_quantity: 1,
    },
    StaticCraftRecipe {
        recipe_id: "craft_ashen_iron_greatsword",
        name: "Ashen Iron Greatsword",
        station_kind: STATION_BLACKSMITHING,
        ingredients: &[
            StaticCraftIngredient {
                item_id: "iron_ore",
                quantity: 5,
            },
            StaticCraftIngredient {
                item_id: "ashen_cap_mushroom",
                quantity: 2,
            },
        ],
        output_item_id: "ashen_iron_greatsword",
        output_quantity: 1,
    },
];

/// Looks up a crafting recipe by its canonical `recipe_id`.
pub fn lookup_recipe(recipe_id: &str) -> Option<&'static StaticCraftRecipe> {
    CRAFT_RECIPES.iter().find(|r| r.recipe_id == recipe_id)
}

/// Returns all authoritative crafting recipes serialized for `CraftRecipesSync`.
pub fn all_recipe_defs() -> Vec<CraftRecipeDef> {
    CRAFT_RECIPES
        .iter()
        .map(StaticCraftRecipe::to_wire)
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::items::lookup_item;
    use std::collections::HashSet;

    #[test]
    fn craft_catalog_has_8_valid_unique_recipes() {
        assert_eq!(CRAFT_RECIPES.len(), 8);
        let mut ids = HashSet::new();
        for recipe in CRAFT_RECIPES {
            assert!(
                ids.insert(recipe.recipe_id),
                "duplicate recipe_id: {}",
                recipe.recipe_id
            );
            assert!(
                recipe.station_kind == STATION_ALCHEMY
                    || recipe.station_kind == STATION_BLACKSMITHING
            );
            assert!(!recipe.ingredients.is_empty());
            assert!(recipe.output_quantity >= 1);
            let output_def = lookup_item(recipe.output_item_id)
                .unwrap_or_else(|| panic!("unknown output item: {}", recipe.output_item_id));
            assert!(recipe.output_quantity <= output_def.max_stack);
            for ing in recipe.ingredients {
                assert!(ing.quantity >= 1);
                assert!(
                    lookup_item(ing.item_id).is_some(),
                    "unknown ingredient item: {}",
                    ing.item_id
                );
            }
        }
    }
}
