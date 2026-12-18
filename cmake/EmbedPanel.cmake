# Turns panel/index.html into a C++ source with the page as a byte array, so
# the driver and rsr200_server serve the panel without files next to them.
#   cmake -DIN=panel/index.html -DOUT=PanelPage.cpp -P EmbedPanel.cmake
file(READ "${IN}" hex HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
string(REGEX REPLACE "((0x[0-9a-f][0-9a-f],){24})" "\\1\n" bytes "${bytes}")
file(WRITE "${OUT}"
"// Generated from panel/index.html by cmake/EmbedPanel.cmake. Do not edit.
#include <cstddef>

namespace rsr200 {
static const unsigned char PAGE[] = {
${bytes}0};
// as declared in src/PanelPage.hpp
extern const char *const PANEL_PAGE = reinterpret_cast<const char *>(PAGE);
extern const std::size_t PANEL_PAGE_SIZE = sizeof(PAGE) - 1;
} // namespace rsr200
")
