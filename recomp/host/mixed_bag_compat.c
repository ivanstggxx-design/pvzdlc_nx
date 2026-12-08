/* Mixed Bag compatibility symbols.
 * pad_input.c uses the conveyor-belt flag supplied by DLC Edition's game_patches.c.
 * Mixed Bag does not use those DLC Edition address hooks, so keep the flag false here. */
int game_belt_level = 0;
