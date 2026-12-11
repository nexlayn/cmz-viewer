// Core data types shared by the XNB parser and (later) the renderer.
// These are plain-old-data structures with no rendering dependencies.
#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <memory>
#include <optional>
#include <variant>
#include <stdexcept>

namespace cmz {

struct XnbException : std::runtime_error {
    explicit XnbException(const std::string& msg) : std::runtime_error("XNB: " + msg) {}
};

// ---------------------------------------------------------------------------
// Math types (XNA layout: row-major matrices, column-vector convention)
// ---------------------------------------------------------------------------
struct Vec2 { float x = 0, y = 0; };
struct Vec3 { float x = 0, y = 0, z = 0; };
struct Vec4 { float x = 0, y = 0, z = 0, w = 0; };
struct Quat { float x = 0, y = 0, z = 0, w = 1; };

// XNA Matrix is stored row-major as M11..M44 (16 floats).
struct Mat4 {
    float m[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    float& operator()(int r, int c) { return m[r * 4 + c]; }
    float operator()(int r, int c) const { return m[r * 4 + c]; }
};

struct Color { uint8_t r = 255, g = 255, b = 255, a = 255; };

struct BoundingSphere { Vec3 center; float radius = 0; };
struct Plane { Vec3 normal; float d = 0; };
struct BoundingBox { Vec3 min, max; };

// XNA Rectangle (content layout: four int32s: X, Y, Width, Height).
struct Rect { int32_t x = 0, y = 0, w = 0, h = 0; };

// ---------------------------------------------------------------------------
// Enumerations (values match XNA 4.0 / MonoGame binary content)
// ---------------------------------------------------------------------------
enum class SurfaceFormat : int32_t {
    Color = 0,
    Bgr565 = 1,
    Bgra5551 = 2,
    Bgra4444 = 3,
    Dxt1 = 4,
    Dxt3 = 5,
    Dxt5 = 6,
    NormalizedByte2 = 7,
    NormalizedByte4 = 8,
    Rgba1010102 = 9,
    Rg32 = 10,
    Rgba64 = 11,
    Alpha8 = 12,
    Single = 13,
    Vector2 = 14,
    Vector4 = 15,
    HalfSingle = 16,
    HalfVector2 = 17,
    HalfVector4 = 18,
    HdrBlendable = 19,
    Bgr32 = 20,
    Bgra32 = 21,
    ColorSRgb = 30,
    Bgr32SRgb = 31,
    Bgra32SRgb = 32,
    Dxt1SRgb = 33,
    Dxt3SRgb = 34,
    Dxt5SRgb = 35,
    RgbPvrtc2Bpp = 50,
    RgbPvrtc4Bpp = 51,
    RgbaPvrtc2Bpp = 52,
    RgbaPvrtc4Bpp = 53,
};

enum class VertexElementFormat : int32_t {
    Single = 0,
    Vector2 = 1,
    Vector3 = 2,
    Vector4 = 3,
    Color = 4,
    Byte4 = 5,
    Short2 = 6,
    Short4 = 7,
    NormalizedShort2 = 8,
    NormalizedShort4 = 9,
    HalfVector2 = 10,
    HalfVector4 = 11,
};

enum class VertexElementUsage : int32_t {
    Position = 0,
    Color = 1,
    TextureCoordinate = 2,
    Normal = 3,
    Binormal = 4,
    Tangent = 5,
    BlendIndices = 6,
    BlendWeight = 7,
    Depth = 8,
    Fog = 9,
    PointSize = 10,
    Sample = 11,
    TessellateFactor = 12,
};

// Bytes per element for a given vertex element format.
inline int vertexElementFormatSize(VertexElementFormat f) {
    switch (f) {
        case VertexElementFormat::Single: return 4;
        case VertexElementFormat::Vector2: return 8;
        case VertexElementFormat::Vector3: return 12;
        case VertexElementFormat::Vector4: return 16;
        case VertexElementFormat::Color: return 4;
        case VertexElementFormat::Byte4: return 4;
        case VertexElementFormat::Short2: return 4;
        case VertexElementFormat::Short4: return 8;
        case VertexElementFormat::NormalizedShort2: return 4;
        case VertexElementFormat::NormalizedShort4: return 8;
        case VertexElementFormat::HalfVector2: return 4;
        case VertexElementFormat::HalfVector4: return 8;
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Parsed content objects
// ---------------------------------------------------------------------------
struct VertexElement {
    int32_t offset = 0;
    VertexElementFormat format = VertexElementFormat::Single;
    VertexElementUsage usage = VertexElementUsage::Position;
    int32_t usageIndex = 0;
};

struct VertexDeclaration {
    int32_t vertexStride = 0;
    std::vector<VertexElement> elements;
};

// A GPU buffer as it exists in the asset file (CPU-side copy).
struct VertexBuffer {
    VertexDeclaration declaration;
    std::vector<uint8_t> data;  // vertexCount * stride bytes
    uint32_t vertexCount = 0;
};

struct IndexBuffer {
    bool sixteenBits = false;
    std::vector<uint8_t> data;  // dataSize bytes
    uint32_t indexCount() const { return static_cast<uint32_t>(data.size()) / (sixteenBits ? 2 : 4); }
};

// One element of an effect value-parameter array (DNAEffect stores arrays
// inline as repeated scalars).
struct EffectArrayElement {
    int32_t i = 0;
    std::string s;
    bool b = false;
    float f = 0;
    Vec2 v2;
    Vec3 v3;
    Vec4 v4;
    Mat4 m;
};

// A compiled effect (FX bytecode blob) plus the parameter overrides that the
// DNAEffect reader attaches (texture bindings + scalar/vector parameters).
struct EffectParameterBinding {
    std::string name;
    // For texture bindings: the external asset path (relative).
    std::optional<std::string> externalTexture;
    // For value parameters:
    std::optional<int32_t> intValue;
    std::optional<float> floatValue;
    std::optional<bool> boolValue;
    std::optional<std::string> stringValue;
    std::optional<Vec2> vec2Value;
    std::optional<Vec3> vec3Value;
    std::optional<Vec4> vec4Value;
    std::optional<Mat4> matValue;
    // Array variant (count > 0): all elements of one scalar type.
    int32_t arraySize = 0;
    int32_t arrayType = -1;  // DNAEffect EffectValueTypes enum value
    std::vector<EffectArrayElement> array;
};

struct Effect {
    std::vector<uint8_t> bytecode;  // compiled FXC blob (empty for external-reference effects)
    std::string externalRef;         // DNAEffect: path to the base Effect asset ("" = none)
    std::vector<EffectParameterBinding> parameters;
};

struct Bone {
    std::string name;
    Mat4 transform;
    int32_t parentIndex = -1;
    std::vector<int32_t> children;
};

struct SkinnedAnimationData;
struct BasicEffectMaterial;

struct MeshPart {
    int32_t vertexOffset = 0;
    int32_t numVertices = 0;
    int32_t startIndex = 0;
    int32_t primitiveCount = 0;
    // Shared-resource indices (into the asset's shared-resource table), -1 if inline/absent.
    int32_t vertexBufferIndex = -1;
    int32_t indexBufferIndex = -1;
    int32_t effectIndex = -1;
};

struct Mesh {
    std::string name;
    int32_t parentBoneIndex = -1;
    BoundingSphere boundingSphere;
    std::vector<MeshPart> parts;
    // The mesh's content tag. CastleMiner Z uses it for skinning data
    // (SkinedAnimationData: skeleton + bind pose + clips) and sometimes for
    // a BasicEffect material; null for untagged meshes.
    std::shared_ptr<SkinnedAnimationData> skin;
    std::shared_ptr<BasicEffectMaterial> material;
};

struct Model {
    std::vector<Bone> bones;
    std::vector<Mesh> meshes;
    int32_t rootBoneIndex = -1;
    // The model's content tag. CastleMiner Z characters/creatures carry a
    // SkinedAnimationData here (skeleton + bind pose + animation clips).
    std::shared_ptr<SkinnedAnimationData> skin;
};

// A decoded Texture2D: per-mip-level CPU pixel data in the asset's native format.
struct Texture2DLevel {
    int32_t width = 0;
    int32_t height = 0;
    std::vector<uint8_t> data;
};

struct Texture2D {
    SurfaceFormat format = SurfaceFormat::Color;
    int32_t width = 0;
    int32_t height = 0;
    std::vector<Texture2DLevel> levels;
};

// Animation clip (DNA.Drawing.Animation.AnimationClip).
struct AnimationClip {
    std::string name;
    int32_t frameRate = 30;
    int64_t durationTicks = 0;
    // Per bone: arrays of keys.
    std::vector<std::vector<Vec3>> positions;
    std::vector<std::vector<Quat>> rotations;
    std::vector<std::vector<Vec3>> scales;
};

// Skeleton (DNA.Drawing.Skeleton): bones with parent indices and bind matrices.
struct SkeletonBone {
    std::string name;
    int32_t parentIndex = -1;
    Mat4 transform;
};

struct Skeleton {
    std::vector<SkeletonBone> bones;
};

// Sprite manager (DNA.Drawing.SpriteManager): a texture + named sub-rectangles.
struct Sprite {
    std::string name;
    int32_t x = 0, y = 0, w = 0, h = 0;
};

struct SpriteManager {
    std::shared_ptr<Texture2D> texture;
    std::vector<Sprite> sprites;
};

// XNA BasicEffect material (BasicEffectReader): a fixed-function-ish material
// with an optional externally-referenced texture.
struct BasicEffectMaterial {
    std::string externalTexture;  // external reference to a Texture2D asset ("" = none)
    Vec3 diffuseColor{1, 1, 1};
    Vec3 emissiveColor{0, 0, 0};
    Vec3 specularColor{0, 0, 0};
    float specularPower = 0;
    float alpha = 1;
    bool vertexColorEnabled = false;
};

// Classic-build skinned characters (aliens/zombies/skeletons/demons/dragons)
// carry their material in the part's effect slot as a SkinnedEffect shared
// resource. Layout decoded empirically from the 1.9.8 content (the SkinnedEffect
// content class itself ships only with the game's Windows XNA framework):
//   string  textureName      - external Texture2D reference ("" = none)
//   int32   weightsPerVertex - bone weights per vertex (always 4 in samples)
//   Vector3 colorA/colorB/colorC - lighting colors (runtime overwrites specular)
//   float   specularPower
//   float   alpha
struct SkinnedEffectMaterial {
    std::string textureName;
    int32_t weightsPerVertex = 4;
    Vec3 colorA{1, 1, 1};
    Vec3 colorB{0, 0, 0};
    Vec3 colorC{1, 1, 1};
    float specularPower = 16;
    float alpha = 1;
};

// XNA SpriteFont (SpriteFontReader). Characters are stored as Unicode code
// points (the content stream is UTF-8; XNA's ContentReader decodes chars that
// way rather than reading fixed-width u16).
struct SpriteFont {
    std::shared_ptr<Texture2D> texture;
    std::vector<Rect> glyphs;      // per character: source rect in the texture
    std::vector<Rect> cropping;    // per character: cropping rect
    std::vector<int32_t> charMap;  // per character code point: glyph index
    int32_t lineSpacing = 0;
    float spacing = 0;
    std::vector<Vec3> kerning;     // per character: kerning adjustments
    std::optional<int32_t> defaultCharacter;
};

// XNA TextureCube (TextureCubeReader): six square faces with mip levels.
// Faces are stored face-major: faces[face * levels + level].
struct TextureCube {
    SurfaceFormat format = SurfaceFormat::Color;
    int32_t size = 0;  // face edge length at level 0
    int32_t levels = 0;
    std::vector<Texture2DLevel> faces;

    const Texture2DLevel& face(int faceIndex, int level) const {
        return faces[static_cast<size_t>(faceIndex) * static_cast<size_t>(levels) + static_cast<size_t>(level)];
    }
};

// DNA.Drawing.Particles.ParticleEffect (particle emitter settings).
struct ParticleEffect {
    std::string texturePath;        // ParticleBase._texturePath (particle texture file name)
    std::string textureAssetRef;    // external reference to the Texture2D asset

    int32_t numTilesWide = 1;
    int32_t numTilesHigh = 1;
    int32_t firstTileToInclude = 0;
    int32_t lastTileToInclude = 0;
    int32_t blendMode = 0;          // DNA.Drawing.Particles.ParticleBlendMode
    int32_t technique = 0;          // DNA.Drawing.Particles.ParticleTechnique
    float distortionScale = 2;
    float distortionAmplitude = 0.2f;
    bool randomizeRotations = true;
    float particlesPerSecond = 100;
    bool localSpace = false;
    bool fadeOut = true;
    int64_t emmissionTime = 0;      // TimeSpan ticks
    int64_t particleLifeTime = 0;   // TimeSpan ticks
    float lifetimeVariation = 0;
    float emitterVelocitySensitivity = 1;
    float minHorizontalVelocity = 0;
    float maxHorizontalVelocity = 0;
    float minVerticalVelocity = 0;
    float maxVerticalVelocity = 0;
    Vec3 gravity;
    float endVelocity = 1;
    Color minColor;
    Color maxColor;
    float minRotateSpeed = 0;
    float maxRotateSpeed = 0;
    float minStartSize = 100;
    float maxStartSize = 100;
    float minEndSize = 100;
    float maxEndSize = 100;
    bool dieAfterEmmision = true;
};

// DNA.Drawing.Animation.SkinedAnimationData: animation clips + skeleton +
// inverse bind poses, attached to skinned meshes as the mesh tag.
struct SkinnedAnimationData {
    // AnimationClips dictionary entries in file order (name -> clip).
    std::vector<std::pair<std::string, std::shared_ptr<AnimationClip>>> clips;
    std::vector<Mat4> inverseBindPose;
    std::shared_ptr<Skeleton> skeleton;
};

// ---------------------------------------------------------------------------
// The parsed asset: a discriminated union of the supported root types, plus
// the shared-resource table and any external references that were encountered.
// ---------------------------------------------------------------------------
struct SharedResource {
    // Each shared resource is one of the graphics objects below.
    std::variant<std::shared_ptr<VertexBuffer>, std::shared_ptr<IndexBuffer>,
                 std::shared_ptr<Effect>, std::shared_ptr<BasicEffectMaterial>,
                 std::shared_ptr<SkinnedEffectMaterial>> value;
    std::string typeName;
};

struct ExternalReference {
    std::string assetPath;  // relative path resolved against the owning asset
    std::string referencedType;
};

struct ParsedAsset {
    std::string assetName;       // e.g. "Props/Weapons/Conventional/AR/Model"
    std::string readerType;      // primary type-reader string from the file

    std::optional<Model> model;
    std::optional<Texture2D> texture;
    std::optional<TextureCube> textureCube;
    std::optional<Effect> effect;
    std::optional<AnimationClip> animation;
    std::optional<SpriteManager> spriteManager;
    std::optional<SpriteFont> font;
    std::optional<ParticleEffect> particleEffect;
    std::optional<SkinnedAnimationData> skinnedAnimation;
    // ArrayReader<Texture> primary objects (e.g. Terrain/Textures.xnb):
    // texture slots in file order; null slots stay null.
    std::vector<std::shared_ptr<Texture2D>> textureArray;

    std::vector<SharedResource> sharedResources;
    std::vector<ExternalReference> externalReferences;

    // Diagnostics collected while parsing (unknown types, skipped data, etc.).
    std::vector<std::string> warnings;
};

}  // namespace cmz
