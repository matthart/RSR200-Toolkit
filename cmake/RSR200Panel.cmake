# rsr200_embed_panel(<target>): builds panel/index.html into <target>, as
# rsr200::PANEL_PAGE (src/PanelPage.hpp). Rebuilt when the page changes.
set(RSR200_PANEL_HTML "${CMAKE_CURRENT_LIST_DIR}/../panel/index.html")
set(RSR200_EMBED_SCRIPT "${CMAKE_CURRENT_LIST_DIR}/EmbedPanel.cmake")
function(rsr200_embed_panel target)
    set(out "${CMAKE_CURRENT_BINARY_DIR}/${target}_PanelPage.cpp")
    add_custom_command(
        OUTPUT "${out}"
        COMMAND "${CMAKE_COMMAND}" "-DIN=${RSR200_PANEL_HTML}" "-DOUT=${out}" -P "${RSR200_EMBED_SCRIPT}"
        DEPENDS "${RSR200_PANEL_HTML}" "${RSR200_EMBED_SCRIPT}"
        COMMENT "Embedding the control panel page"
        VERBATIM)
    target_sources(${target} PRIVATE "${out}")
endfunction()
