# Maul Unicode's release tag and its MUNI_RESULTS_VERSION. The text
# component fetches it (cmake/TextDependencies.cmake, which checks the
# results version against the release's header), and the Window glue
# checks that Maul Window was built and tested with a release ours can
# stand in for (cmake/Window.cmake), so both are set whether or not the
# text component is built.

set(MAUL_UI_UNICODE_VERSION 1.3.2)
set(MAUL_UI_UNICODE_RESULTS_VERSION 2)
