# Civilization

The world contains nine countries arranged on a 3x3 grid. Each country has a capital city and five countryside sites: a farm, a mine, a factory, a stadium and a fort.

## State

`OgCiv` in `include/og/civ.h` holds the countries, companies, sports teams, players, organizations, buildings and treaties. It is stored inside `OgWorld` as an extended save record and replicated through world deltas.

## Simulation

The coordinator advances one simulated day every 30 seconds with `og_civ_day`. Companies produce and consume goods, markets adjust prices, governments collect taxes and hold elections, and countries trade, form alliances and fight wars.

## Player actions

Players send `OG_ACT_CIV` actions whose `material` field is a `CivOp`. The coordinator validates each action on a copy of the world before committing it.

## Interface

Press **O** in game to open the world overview in `src/gameplay/civ_ui.c`. **J** opens jobs, **K** markets and **N** news. Custom bindings take priority.
