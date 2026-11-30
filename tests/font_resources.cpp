#include "FontResources.h"
#include <filesystem>
#include <stdexcept>

// A packaged app prefers its own fonts; a development build uses the source link.
int main(int argc, char** argv) {
    if (argc != 2) throw std::runtime_error("Expected the source resources directory");
    const std::filesystem::path resources{argv[1]};
    const auto development = resources / "native";
    if (calendar::fontResourceDirectory(resources, "unused") != development)
        throw std::runtime_error("The app did not prefer bundled fonts");
    if (calendar::fontResourceDirectory({}, development) != development ||
        calendar::fontResourceDirectory(resources / "not-a-bundle", development) != development)
        throw std::runtime_error("The development font fallback was not used");
}
