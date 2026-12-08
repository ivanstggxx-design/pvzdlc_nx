/* Mixed Bag compatibility symbols.
 * pad_input.c uses the conveyor-belt flag supplied by DLC Edition's game_patches.c.
 * Mixed Bag does not use those DLC Edition address hooks, so keep the flag false.
 * overlay.c calls game_frame_begin() from a DLC hook; there is no equivalent hook in Mixed Bag. */
int game_belt_level = 0;
void game_frame_begin(void) {}
