// XNB content-graph reader: type-reader table + object graph, faithful to
// XNA 4.0 / MonoGame ContentReader semantics (see THIRD_PARTY_NOTICES.md for
// the MonoGame MIT-licensed references this port follows).
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "parsing/XnbTypes.h"

namespace cmz {

// A loosely-typed value read from the content graph.
struct Value {
    enum class Kind {
        Null,
        String,
        Boolean,
        Int32,
        Int64,
        Single,
        Vector2,
        Vector3,
        Vector4,
        Quaternion,
        Matrix,
        Color,
        BoundingSphere,
        BoundingBox,
        Plane,
        Rectangle,
        Point,
        TimeSpan,
        DateTime,
        Enum,
        Array,
        List,
        Dictionary,
        Model,
        Texture2D,
        Effect,
        VertexBuffer,
        IndexBuffer,
        VertexDeclaration,
        AnimationClip,
        Skeleton,
        SpriteManager,
        SpriteFont,
        TextureCube,
        ParticleEffect,
        SkinnedAnimation,
        BasicEffectMaterial,
        SkinnedEffectMaterial,
        Unknown,
    };

    Kind kind = Kind::Null;
    std::string typeName;  // originating type-reader string (diagnostics)

    std::string str;
    bool boolean = false;
    int32_t integer = 0;
    int64_t integer64 = 0;
    float floating = 0;
    Vec2 vec2;
    Vec3 vec3;
    Vec4 vec4;
    Quat quat;
    Mat4 matrix;
    Color color;
    BoundingSphere sphere;
    BoundingBox box;
    Plane plane;
    struct Rect { int32_t x, y, w, h; } rect;
    struct Pt { int32_t x, y; } point;

    std::shared_ptr<Model> model;
    std::shared_ptr<Texture2D> texture;
    std::shared_ptr<TextureCube> textureCube;
    std::shared_ptr<Effect> effect;
    std::shared_ptr<VertexBuffer> vertexBuffer;
    std::shared_ptr<IndexBuffer> indexBuffer;
    std::shared_ptr<VertexDeclaration> declaration;
    std::shared_ptr<AnimationClip> animation;
    std::shared_ptr<Skeleton> skeleton;
    std::shared_ptr<SpriteManager> spriteManager;
    std::shared_ptr<SpriteFont> font;
    std::shared_ptr<ParticleEffect> particleEffect;
    std::shared_ptr<SkinnedAnimationData> skinnedAnimation;
    std::shared_ptr<BasicEffectMaterial> basicEffect;
    std::shared_ptr<SkinnedEffectMaterial> skinnedEffect;

    std::vector<Value> items;                    // Array / List / Dictionary values
    std::vector<std::pair<Value, Value>> pairs;  // Dictionary entries
};

// Callback used by the DNAEffect reader to pull in referenced assets.
// The loader resolves `assetPath` (relative to the current asset) and returns
// the parsed asset, or nullptr if unavailable.
using ExternalAssetLoader = std::function<std::shared_ptr<ParsedAsset>(const std::string& assetPath)>;

class ContentReader {
public:
    ContentReader(std::vector<uint8_t> payload, std::string assetName, ExternalAssetLoader externalLoader);

    // Reads type table + primary object + shared resources.
    ParsedAsset readAsset();

    // Reads only the type-reader table (for auditing); throws on bad table.
    std::vector<std::string> readTypeTableOnly();

    // Diagnostics accumulated during parsing.
    const std::vector<std::string>& warnings() const { return warnings_; }

private:
    std::vector<uint8_t> data_;
    std::size_t pos_ = 0;
    std::string assetName_;
    ExternalAssetLoader externalLoader_;
    std::vector<std::string> warnings_;
    std::vector<std::string> typeReaders_;  // reader class strings, index = table slot
    std::vector<std::string> typeTargets_;  // resolved target type names (parallel)
    ParsedAsset asset_;

    // --- low-level reads (throw on truncation) ---
    uint8_t readByte();
    int8_t readSByte();
    int16_t readInt16();
    uint16_t readUInt16();
    int32_t readInt32();
    uint32_t readUInt32();
    int64_t readInt64();
    uint64_t readUInt64();
    float readSingle();
    double readDouble();
    bool readBoolean();
    // XNA's ContentReader is a BinaryReader over a UTF-8 stream, so ReadChar
    // decodes a variable-width UTF-8 sequence (1-4 bytes) into a code point.
    int32_t readChar();
    int32_t read7BitEncodedInt();
    std::string readString();
    void readBytes(void* dst, std::size_t n);

    Vec2 readVector2();
    Vec3 readVector3();
    Vec4 readVector4();
    Quat readQuaternion();
    Mat4 readMatrix();
    Color readColor();
    BoundingSphere readBoundingSphere();
    BoundingBox readBoundingBox();
    Plane readPlane();

    // --- graph ---
    Value readObject();                 // 7-bit index dispatch
    Value readObjectByReader(int readerIndex);  // direct type-reader invocation
    Value readObjectDispatch(int readerIndex);  // actual per-reader implementation
    void readTypeTable();
    void readSharedResources();

    // Reader implementations (return populated Value).
    Value readStringObject();
    Value readModel();
    Value readTexture2D();
    Value readTextureCube();
    Value readEffect();
    Value readBasicEffect();
    Value readSkinnedEffect();
    Value readSpriteFont();
    Value readParticleEffect();
    Value readSkinnedAnimationData();
    Value readVertexBuffer();
    Value readIndexBuffer();
    Value readVertexDeclaration();
    Value readArray();
    Value readList();
    Value readEnum();
    Value readNullable();
    Value readDictionary();
    Value readDnaEffect();
    Value readAnimationClip();
    Value readSkeleton();
    Value readSpriteManager();

    // Helpers
    static std::string readerClassName(const std::string& fullTypeString);
    int findReader(const std::string& readerClassName) const;
    std::string resolveExternalReference(const std::string& expectedType);
    void warn(const std::string& msg);

    int currentReaderIndex_ = -1;  // reader currently executing (for nested reads)
};

}  // namespace cmz
