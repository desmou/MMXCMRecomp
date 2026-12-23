#pragma once
// Difficulty is one setting for every campaign, whichever save is loaded: graphics.cfg's difficulty, which the
// settings page, the launchers and RecompLauncher's settings share.
void install_difficulty();
int campaign_difficulty();
// The New Game screen's choice: saved, and the campaign it starts plays at it.
void choose_new_game_difficulty(int mode);
// The settings page's Apply, which saves graphics.cfg itself: the game plays at it from now on.
void choose_campaign_difficulty(int mode);
