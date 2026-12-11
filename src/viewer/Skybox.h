// Skybox: renders a cubemap background from the game's original TextureCube
// sky assets (Content/Textures/Skys/*.xnb). Loads them straight from XNB via
// the existing parser — no external assets. Falls back to the plain clear
// color when no skyboxes are found.
#pragma once

#include <GL/glcorearb.h>
#include <string>
#include <vector>

#include "parsing/XnbTypes.h"
#include "viewer/TextureCache.h"

namespace cmz {

class Skybox {
public:
    // Compiles the skybox shader and creates the cube geometry.
    bool init();
    void shutdown();

    // Scans `dir` for *.xnb files, loads every TextureCube asset found and
    // uploads it through `texCache`. Unreadable / non-cube assets are skipped
    // gracefully. The parsed assets are kept alive here so their texture data
    // stays valid for the lifetime of the Skybox.
    void loadFromDirectory(const std::string& dir, TextureCache& texCache);

    const std::vector<std::string>& names() const { return names_; }
    int selected() const { return selected_; }
    void setSelected(int i) { selected_ = (i >= 0 && i < (int)names_.size()) ? i : -1; }
    bool valid() const { return selected_ >= 0 && selected_ < (int)cubeIds_.size(); }

    // Draws the selected skybox at the far plane. `viewRot` is the camera view
    // matrix with its translation column zeroed; `proj` the projection matrix.
    // Depth writes are disabled internally so the sky never occludes geometry.
    void draw(const float viewRot[16], const float proj[16]);

private:
    GLuint program_ = 0;
    GLint locViewRot_ = -1;
    GLint locProj_ = -1;
    GLint locTex_ = -1;
    GLuint vao_ = 0;
    GLuint vbo_ = 0;

    // Parsed cube assets (kept alive) + parallel name/GL-id lists.
    std::vector<ParsedAsset> assets_;
    std::vector<std::string> names_;
    std::vector<GLuint> cubeIds_;
    int selected_ = -1;
};

}  // namespace cmz