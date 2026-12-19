#pragma once
// Where a player lands in another dimension when there is no portal: somewhere safe near the
// matching spot (Overworld x/z divided by 8 in the Nether).
// Fills feet coordinates. If nothing is safe, builds a small netherrack platform there.
void findNetherArrival(float fromX, float fromZ, float& x, float& feetY, float& z);

// The End's arrival platform: a 5x5 obsidian floor with free space above it. Rebuilds whatever is missing
// (as saved block edits, so it stays) and gives the standing place, feet coordinates.
void prepareEndArrival(float& x, float& feetY, float& z);
