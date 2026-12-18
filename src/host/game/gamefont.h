#pragma once
// The game's own list font (TMNF/TMUF) as an ImGui font, for the search bar over the game's lists (gamefont_core.h).
struct ImFont;

namespace horizon {

// ImGui thread, inside a frame. Built on the first call from the game's font file; nullptr when the file is missing or
// not the one I know (the caller uses Horizon's font then). The font has its own small atlas and texture, so a theme
// switch or a new UI scale never touches it.
ImFont* gameListFont();

} // namespace horizon
