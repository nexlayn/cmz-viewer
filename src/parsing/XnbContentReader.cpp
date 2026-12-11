#include "parsing/XnbContentReader.h"

#include <algorithm>
#include <cstring>
#include <set>

namespace cmz {

namespace {

// Extracts the type name portion of a type-reader table entry, i.e. everything
// before the comma that separates it from the assembly name. The type name may
// itself contain commas inside generic arguments ("[[T, asm]]"), so the
// separator is the first comma at bracket depth 0.
std::string readerTypeName(const std::string& s) {
    int depth = 0;
    std::size_t comma = std::string::npos;
    for (std::size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (c == '[') depth++;
        else if (c == ']') depth--;
        else if (c == ',' && depth == 0) { comma = i; break; }
    }
    std::string name = (comma == std::string::npos) ? s : s.substr(0, comma);
    while (!name.empty() && (name.back() == ' ' || name.back() == '\t')) name.pop_back();
    std::size_t start = 0;
    while (start < name.size() && (name[start] == ' ' || name[start] == '\t')) start++;
    return name.substr(start);
}

// Simple class name used for dispatch:
//   "Microsoft.Xna.Framework.Content.Texture2DReader"        -> "Texture2DReader"
//   "System.ArrayReader`1[[System.Single, mscorlib]]"        -> "ArrayReader"
//   "DNA.Drawing.Skeleton+Reader"                            -> "Reader" (match DNA by full name)
std::string simpleClassName(const std::string& typeName) {
    std::string base = typeName;
    auto dbl = base.find("[[");
    if (dbl != std::string::npos) base = base.substr(0, dbl);
    auto tick = base.find('`');
    if (tick != std::string::npos) base = base.substr(0, tick);
    auto pos = base.find_last_of(".+");
    return (pos == std::string::npos) ? base : base.substr(pos + 1);
}

// Extracts the generic arguments of a reader type name.
//   "System.ArrayReader`1[[System.Single, mscorlib]]"      -> {"System.Single, mscorlib"}
//   "System.Collections.Generic.DictionaryReader`2[[K, a],[V, a]]" -> {"K, a", "V, a"}
// Each returned argument is the full assembly-qualified argument text; trim at
// the first comma to get the bare type name.
std::vector<std::string> genericArgs(const std::string& typeName) {
    std::vector<std::string> args;
    auto dbl = typeName.find("[[");
    if (dbl == std::string::npos) return args;
    auto close = typeName.rfind("]]");
    if (close == std::string::npos || close < dbl) return args;
    std::string inner = typeName.substr(dbl + 2, close - dbl - 2);

    std::size_t start = 0;
    for (;;) {
        auto sep = inner.find("],[", start);
        if (sep == std::string::npos) {
            args.push_back(inner.substr(start));
            break;
        }
        args.push_back(inner.substr(start, sep - start));
        start = sep + 3;  // skip "],["
    }
    for (auto& a : args) {
        while (!a.empty() && (a.front() == ' ' || a.front() == '\t')) a.erase(a.begin());
        while (!a.empty() && (a.back() == ' ' || a.back() == '\t')) a.pop_back();
    }
    return args;
}

// Bare type name of a generic argument (strip the ", assembly" suffix).
std::string bareType(const std::string& argText) {
    auto comma = argText.find(',');
    std::string t = (comma == std::string::npos) ? argText : argText.substr(0, comma);
    while (!t.empty() && (t.back() == ' ' || t.back() == '\t')) t.pop_back();
    return t;
}

// First generic argument of a type-reader table entry, as a bare type name
// ("System.ArrayReader`1[[System.Single, mscorlib]]" -> "System.Single").
std::string firstGenericArg(const std::string& readerEntry) {
    auto args = genericArgs(readerTypeName(readerEntry));
    return args.empty() ? std::string() : bareType(args[0]);
}

// Map a CLR type name to the reader class name that reads it. Accepts both
// bare names ("System.Int32") and assembly-qualified names
// ("System.Int32, mscorlib, Version=..."). Returns "" for unknown types.
std::string readerForType(const std::string& rawTypeName) {
    const std::string typeName = bareType(rawTypeName);
    if (typeName == "System.String") return "StringReader";
    if (typeName == "System.Boolean") return "BooleanReader";
    if (typeName == "System.Byte") return "ByteReader";
    if (typeName == "System.SByte") return "SByteReader";
    if (typeName == "System.Char") return "CharReader";
    if (typeName == "System.Int16") return "Int16Reader";
    if (typeName == "System.UInt16") return "UInt16Reader";
    if (typeName == "System.Int32") return "Int32Reader";
    if (typeName == "System.UInt32") return "UInt32Reader";
    if (typeName == "System.Int64") return "Int64Reader";
    if (typeName == "System.UInt64") return "UInt64Reader";
    if (typeName == "System.Single") return "SingleReader";
    if (typeName == "System.Double") return "DoubleReader";
    if (typeName == "Microsoft.Xna.Framework.Vector2") return "Vector2Reader";
    if (typeName == "Microsoft.Xna.Framework.Vector3") return "Vector3Reader";
    if (typeName == "Microsoft.Xna.Framework.Vector4") return "Vector4Reader";
    if (typeName == "Microsoft.Xna.Framework.Quaternion") return "QuaternionReader";
    if (typeName == "Microsoft.Xna.Framework.Matrix") return "MatrixReader";
    if (typeName == "Microsoft.Xna.Framework.Color") return "ColorReader";
    if (typeName == "Microsoft.Xna.Framework.BoundingSphere") return "BoundingSphereReader";
    if (typeName == "Microsoft.Xna.Framework.BoundingBox") return "BoundingBoxReader";
    if (typeName == "Microsoft.Xna.Framework.Plane") return "PlaneReader";
    if (typeName == "Microsoft.Xna.Framework.Rectangle") return "RectangleReader";
    if (typeName == "Microsoft.Xna.Framework.Point") return "PointReader";
    if (typeName == "System.TimeSpan") return "TimeSpanReader";
    if (typeName == "System.DateTime") return "DateTimeReader";
    if (typeName == "Microsoft.Xna.Framework.Graphics.VertexBuffer") return "VertexBufferReader";
    if (typeName == "Microsoft.Xna.Framework.Graphics.IndexBuffer") return "IndexBufferReader";
    if (typeName == "Microsoft.Xna.Framework.Graphics.VertexDeclaration") return "VertexDeclarationReader";
    if (typeName == "Microsoft.Xna.Framework.Graphics.Texture2D") return "Texture2DReader";
    if (typeName == "Microsoft.Xna.Framework.Graphics.Model") return "ModelReader";
    if (typeName == "Microsoft.Xna.Framework.Graphics.Effect") return "EffectReader";
    return {};
}

// True only for CLR value types (primitives + math structs). XNA graphics
// objects (VertexBuffer, Model, Texture2D, Effect, ...) are reference types:
// arrays of them carry a per-element type-reader index, arrays of value types
// do not (see MonoGame's ArrayReader).
bool isValueTypeName(const std::string& rawTypeName) {
    static const char* valueTypes[] = {
        "System.Boolean", "System.Byte", "System.SByte", "System.Char",
        "System.Int16", "System.UInt16", "System.Int32", "System.UInt32",
        "System.Int64", "System.UInt64", "System.Single", "System.Double",
        "Microsoft.Xna.Framework.Vector2", "Microsoft.Xna.Framework.Vector3",
        "Microsoft.Xna.Framework.Vector4", "Microsoft.Xna.Framework.Quaternion",
        "Microsoft.Xna.Framework.Matrix", "Microsoft.Xna.Framework.Color",
        "Microsoft.Xna.Framework.BoundingSphere", "Microsoft.Xna.Framework.BoundingBox",
        "Microsoft.Xna.Framework.Plane", "Microsoft.Xna.Framework.Rectangle",
        "Microsoft.Xna.Framework.Point", "System.TimeSpan", "System.DateTime",
    };
    const std::string typeName = bareType(rawTypeName);
    for (const char* vt : valueTypes)
        if (typeName == vt) return true;
    return false;
}

}  // namespace

// ---------------------------------------------------------------------------
// Low-level reads
// ---------------------------------------------------------------------------
uint8_t ContentReader::readByte() {
    if (pos_ >= data_.size()) throw XnbException("unexpected end of content stream");
    return data_[pos_++];
}

int8_t ContentReader::readSByte() { return static_cast<int8_t>(readByte()); }

int16_t ContentReader::readInt16() {
    uint16_t v = readUInt16();
    return static_cast<int16_t>(v);
}

uint16_t ContentReader::readUInt16() {
    uint16_t lo = readByte(), hi = readByte();
    return static_cast<uint16_t>(lo | (hi << 8));
}

int32_t ContentReader::readInt32() {
    uint32_t lo = readByte(), b1 = readByte(), b2 = readByte(), hi = readByte();
    return static_cast<int32_t>(lo | (b1 << 8) | (b2 << 16) | (hi << 24));
}

uint32_t ContentReader::readUInt32() { return static_cast<uint32_t>(readInt32()); }

int64_t ContentReader::readInt64() {
    uint64_t lo = readUInt32(), hi = readUInt32();
    return static_cast<int64_t>(lo | (hi << 32));
}

uint64_t ContentReader::readUInt64() { return static_cast<uint64_t>(readInt64()); }

float ContentReader::readSingle() {
    uint32_t bits = readUInt32();
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

double ContentReader::readDouble() {
    uint64_t bits = readUInt64();
    double d;
    std::memcpy(&d, &bits, 8);
    return d;
}

bool ContentReader::readBoolean() { return readByte() != 0; }

int32_t ContentReader::readChar() {
    // XNA's ContentReader wraps a UTF-8 stream, so ReadChar decodes a
    // variable-width UTF-8 sequence (1-4 bytes) instead of a fixed u16.
    uint8_t b0 = readByte();
    if (b0 < 0x80) return b0;
    uint32_t cp;
    int extra;
    if (b0 < 0xC0) throw XnbException("invalid UTF-8 continuation byte in char");
    else if (b0 < 0xE0) { cp = b0 & 0x1Fu; extra = 1; }
    else if (b0 < 0xF0) { cp = b0 & 0x0Fu; extra = 2; }
    else if (b0 < 0xF8) { cp = b0 & 0x07u; extra = 3; }
    else throw XnbException("invalid UTF-8 lead byte in char");
    for (int i = 0; i < extra; i++) {
        uint8_t b = readByte();
        if ((b & 0xC0) != 0x80) throw XnbException("invalid UTF-8 continuation byte in char");
        cp = (cp << 6) | (b & 0x3Fu);
    }
    return static_cast<int32_t>(cp);
}

int32_t ContentReader::read7BitEncodedInt() {
    uint32_t count = 0;
    int shift = 0;
    for (;;) {
        if (shift == 5 * 7) throw XnbException("7-bit encoded int overflow");
        uint8_t b = readByte();
        count |= static_cast<uint32_t>(b & 0x7F) << shift;
        shift += 7;
        if ((b & 0x80) == 0) break;
    }
    return static_cast<int32_t>(count);
}

std::string ContentReader::readString() {
    uint32_t byteCount = static_cast<uint32_t>(read7BitEncodedInt());
    if (byteCount > data_.size() - pos_) throw XnbException("string extends past end of stream");
    std::string s(reinterpret_cast<const char*>(data_.data() + pos_), byteCount);
    pos_ += byteCount;
    return s;
}

void ContentReader::readBytes(void* dst, std::size_t n) {
    if (pos_ + n > data_.size()) throw XnbException("read past end of content stream");
    std::memcpy(dst, data_.data() + pos_, n);
    pos_ += n;
}

Vec2 ContentReader::readVector2() { return Vec2{readSingle(), readSingle()}; }
Vec3 ContentReader::readVector3() { return Vec3{readSingle(), readSingle(), readSingle()}; }
Vec4 ContentReader::readVector4() { return Vec4{readSingle(), readSingle(), readSingle(), readSingle()}; }
Quat ContentReader::readQuaternion() { return Quat{readSingle(), readSingle(), readSingle(), readSingle()}; }

Mat4 ContentReader::readMatrix() {
    Mat4 m;
    for (int i = 0; i < 16; i++) m.m[i] = readSingle();
    return m;
}

Color ContentReader::readColor() { return Color{readByte(), readByte(), readByte(), readByte()}; }

BoundingSphere ContentReader::readBoundingSphere() {
    BoundingSphere s;
    s.center = readVector3();
    s.radius = readSingle();
    return s;
}

BoundingBox ContentReader::readBoundingBox() {
    BoundingBox b;
    b.min = readVector3();
    b.max = readVector3();
    return b;
}

Plane ContentReader::readPlane() {
    Plane p;
    p.normal = readVector3();
    p.d = readSingle();
    return p;
}

// ---------------------------------------------------------------------------
// Construction / asset-level read
// ---------------------------------------------------------------------------
ContentReader::ContentReader(std::vector<uint8_t> payload, std::string assetName,
                             ExternalAssetLoader externalLoader)
    : data_(std::move(payload)), assetName_(std::move(assetName)), externalLoader_(std::move(externalLoader)) {}

void ContentReader::warn(const std::string& msg) { warnings_.push_back(msg); }

std::string ContentReader::readerClassName(const std::string& full) { return readerTypeName(full); }

void ContentReader::readTypeTable() {
    int32_t count = read7BitEncodedInt();
    if (count < 0 || count > 4096) throw XnbException("implausible type-reader count " + std::to_string(count));
    typeReaders_.reserve(static_cast<size_t>(count));
    for (int32_t i = 0; i < count; i++) {
        typeReaders_.push_back(readString());
        readInt32();  // type-reader version (always 0 in practice)
    }
}

Value ContentReader::readObject() {
    int32_t idx = read7BitEncodedInt();
    if (idx == 0) {
        Value v;
        v.kind = Value::Kind::Null;
        return v;
    }
    if (idx > static_cast<int32_t>(typeReaders_.size()))
        throw XnbException("type reader index " + std::to_string(idx) + " out of range");
    return readObjectByReader(idx - 1);
}

Value ContentReader::readObjectByReader(int readerIndex) {
    Value v = readObjectDispatch(readerIndex);
    if (v.typeName.empty() && readerIndex >= 0 && readerIndex < static_cast<int32_t>(typeReaders_.size()))
        v.typeName = typeReaders_[readerIndex];
    return v;
}

Value ContentReader::readObjectDispatch(int readerIndex) {
    if (readerIndex < 0 || readerIndex >= static_cast<int32_t>(typeReaders_.size()))
        throw XnbException("type reader index out of range");

    const std::string& full = typeReaders_[readerIndex];
    const std::string typeName = readerTypeName(full);   // may include generic args
    const std::string cls = simpleClassName(typeName);   // e.g. "Texture2DReader"
    int saved = currentReaderIndex_;
    currentReaderIndex_ = readerIndex;
    struct Restore { ContentReader& r; int v; ~Restore() { r.currentReaderIndex_ = v; } } restore{*this, saved};

    Value v;
    v.typeName = full;

    auto fail = [&](const char* what) -> Value {
        throw XnbException("asset '" + assetName_ + "': unhandled content type '" + typeName + "' (" + what + ")");
    };

    // --- CastleMiner Z custom (DNA) readers: matched by full type name ---
    if (typeName == "DNA.Drawing.Animation.AnimationClip+Reader") return readAnimationClip();
    if (typeName == "DNA.Drawing.Effects.DNAEffect+Reader") return readDnaEffect();
    if (typeName == "DNA.Drawing.Skeleton+Reader") return readSkeleton();
    if (typeName == "DNA.Drawing.SpriteManager+SpriteManagerReader") return readSpriteManager();

    // --- reflective readers (DNA types serialized via reflection) ---
    if (cls == "ReflectiveReader") {
        std::string targetType = firstGenericArg(typeReaders_[readerIndex]);
        if (targetType.find("ParticleEffect") != std::string::npos) return readParticleEffect();
        if (targetType.find("SkinedAnimationData") != std::string::npos) return readSkinnedAnimationData();
        if (targetType.find("AnimationData") != std::string::npos) {
            // ReflectiveReader<AnimationData>: the base class's only member is
            // the AnimationClips dictionary (an objref to a DictionaryReader).
            Value dict = readObject();
            if (dict.kind == Value::Kind::Dictionary) {
                auto skinned = std::make_shared<SkinnedAnimationData>();
                for (auto& kv : dict.pairs) {
                    std::string name = (kv.first.kind == Value::Kind::String) ? kv.first.str : std::string();
                    skinned->clips.emplace_back(std::move(name), kv.second.animation);
                }
                Value out;
                out.kind = Value::Kind::SkinnedAnimation;
                out.skinnedAnimation = std::move(skinned);
                return out;
            }
            return dict;  // null or unexpected
        }
        return fail(("unsupported ReflectiveReader target '" + targetType + "'").c_str());
    }

    // --- strings & primitives ---
    if (cls == "StringReader") return readStringObject();
    if (cls == "BooleanReader") { v.kind = Value::Kind::Boolean; v.boolean = readBoolean(); return v; }
    if (cls == "ByteReader") { v.kind = Value::Kind::Int32; v.integer = readByte(); return v; }
    if (cls == "SByteReader") { v.kind = Value::Kind::Int32; v.integer = readSByte(); return v; }
    if (cls == "CharReader") { v.kind = Value::Kind::Int32; v.integer = readChar(); return v; }
    if (cls == "Int16Reader") { v.kind = Value::Kind::Int32; v.integer = readInt16(); return v; }
    if (cls == "UInt16Reader") { v.kind = Value::Kind::Int32; v.integer = readUInt16(); return v; }
    if (cls == "Int32Reader") { v.kind = Value::Kind::Int32; v.integer = readInt32(); return v; }
    if (cls == "UInt32Reader") { v.kind = Value::Kind::Int32; v.integer = static_cast<int32_t>(readUInt32()); return v; }
    if (cls == "Int64Reader") { v.kind = Value::Kind::Int64; v.integer64 = readInt64(); return v; }
    if (cls == "UInt64Reader") { v.kind = Value::Kind::Int64; v.integer64 = static_cast<int64_t>(readUInt64()); return v; }
    if (cls == "SingleReader") { v.kind = Value::Kind::Single; v.floating = readSingle(); return v; }
    if (cls == "DoubleReader") { v.kind = Value::Kind::Single; v.floating = static_cast<float>(readDouble()); return v; }

    // --- math ---
    if (cls == "Vector2Reader") { v.kind = Value::Kind::Vector2; v.vec2 = readVector2(); return v; }
    if (cls == "Vector3Reader") { v.kind = Value::Kind::Vector3; v.vec3 = readVector3(); return v; }
    if (cls == "Vector4Reader") { v.kind = Value::Kind::Vector4; v.vec4 = readVector4(); return v; }
    if (cls == "QuaternionReader") { v.kind = Value::Kind::Quaternion; v.quat = readQuaternion(); return v; }
    if (cls == "MatrixReader") { v.kind = Value::Kind::Matrix; v.matrix = readMatrix(); return v; }
    if (cls == "ColorReader") { v.kind = Value::Kind::Color; v.color = readColor(); return v; }
    if (cls == "BoundingSphereReader") { v.kind = Value::Kind::BoundingSphere; v.sphere = readBoundingSphere(); return v; }
    if (cls == "BoundingBoxReader") { v.kind = Value::Kind::BoundingBox; v.box = readBoundingBox(); return v; }
    if (cls == "PlaneReader") { v.kind = Value::Kind::Plane; v.plane = readPlane(); return v; }
    if (cls == "RectangleReader") {
        v.kind = Value::Kind::Rectangle;
        v.rect = Value::Rect{readInt32(), readInt32(), readInt32(), readInt32()};
        return v;
    }
    if (cls == "PointReader") {
        v.kind = Value::Kind::Point;
        v.point = Value::Pt{readInt32(), readInt32()};
        return v;
    }
    if (cls == "TimeSpanReader") { v.kind = Value::Kind::TimeSpan; v.integer64 = readInt64(); return v; }
    if (cls == "DateTimeReader") {
        v.kind = Value::Kind::DateTime;
        // .NET DateTime: date data (ulong ticks-ish) + time data; layout: Int64 dateData, Int32 timeData
        v.integer64 = readInt64();
        readInt32();
        return v;
    }

    // --- graphics objects ---
    if (cls == "ModelReader") return readModel();
    if (cls == "Texture2DReader") return readTexture2D();
    if (cls == "TextureCubeReader") return readTextureCube();
    if (cls == "VertexBufferReader") return readVertexBuffer();
    if (cls == "IndexBufferReader") return readIndexBuffer();
    if (cls == "VertexDeclarationReader") return readVertexDeclaration();
    if (cls == "EffectReader") return readEffect();
    if (cls == "BasicEffectReader") return readBasicEffect();
    if (cls == "SkinnedEffectReader") return readSkinnedEffect();
    if (cls == "SpriteFontReader") return readSpriteFont();

    // --- external references (content-asset path placeholders) ---
    if (cls == "ExternalReferenceReader") {
        v.kind = Value::Kind::String;
        v.str = readString();
        if (!v.str.empty()) asset_.externalReferences.push_back({v.str, "ExternalReference"});
        return v;
    }

    // --- containers ---
    if (cls == "ArrayReader") return readArray();
    if (cls == "ListReader") return readList();
    if (cls == "EnumReader") return readEnum();
    if (cls == "NullableReader") return readNullable();
    if (cls == "DictionaryReader") return readDictionary();

    return fail("no parser implemented");
}

Value ContentReader::readStringObject() {
    Value v;
    v.kind = Value::Kind::String;
    v.str = readString();
    return v;
}

// Find the type-reader index whose reader class matches `clsName` (first hit).
int ContentReader::findReader(const std::string& clsName) const {
    for (int i = 0; i < static_cast<int>(typeReaders_.size()); i++)
        if (simpleClassName(readerTypeName(typeReaders_[i])) == clsName) return i;
    return -1;
}

Value ContentReader::readModel() {
    Value v;
    v.kind = Value::Kind::Model;
    auto model = std::make_shared<Model>();

    uint32_t boneCount = readUInt32();
    if (boneCount > 100000) throw XnbException("implausible bone count");
    model->bones.resize(boneCount);

    for (uint32_t i = 0; i < boneCount; i++) {
        // Exactly one objref per bone name (MonoGame ModelReader: ReadObject<string>).
        // Null names are legal (root bones in the classic build) - read ONE object only.
        Value nameVal = readObject();
        model->bones[i].name = (nameVal.kind == Value::Kind::String) ? nameVal.str : std::string();
        model->bones[i].transform = readMatrix();
        model->bones[i].parentIndex = -1;
    }

    // Bone hierarchy
    auto readBoneRef = [&]() -> int32_t {
        uint32_t boneId;
        if (boneCount < 255) boneId = readByte();
        else boneId = readUInt32();
        return (boneId != 0) ? static_cast<int32_t>(boneId) - 1 : -1;
    };

    for (uint32_t i = 0; i < boneCount; i++) {
        int32_t parent = readBoneRef();
        model->bones[i].parentIndex = parent;
        uint32_t childCount = readUInt32();
        model->bones[i].children.reserve(childCount);
        for (uint32_t j = 0; j < childCount; j++) {
            int32_t child = readBoneRef();
            if (child != -1) model->bones[i].children.push_back(child);
        }
    }

    int32_t meshCount = readInt32();
    if (meshCount < 0 || meshCount > 100000) throw XnbException("implausible mesh count");
    model->meshes.resize(static_cast<size_t>(meshCount));

    for (int32_t i = 0; i < meshCount; i++) {
        Mesh& mesh = model->meshes[i];
        Value nameVal = readObject();
        mesh.name = (nameVal.kind == Value::Kind::String) ? nameVal.str : std::string();
        mesh.parentBoneIndex = readBoneRef();
        mesh.boundingSphere = readBoundingSphere();

        // Tag: CastleMiner Z attaches SkinedAnimationData (skinning: skeleton +
        // bind pose + clips) or a BasicEffectMaterial to meshes.
        Value tag = readObject();
        switch (tag.kind) {
            case Value::Kind::Null:
                break;
            case Value::Kind::SkinnedAnimation:
                mesh.skin = tag.skinnedAnimation;
                break;
            case Value::Kind::BasicEffectMaterial:
                mesh.material = tag.basicEffect;
                break;
            default:
                warn("mesh '" + mesh.name + "' has non-null tag of type '" + tag.typeName + "' (discarded)");
                break;
        }

        int32_t partCount = readInt32();
        if (partCount < 0 || partCount > 1000000) throw XnbException("implausible mesh-part count");
        mesh.parts.resize(static_cast<size_t>(partCount));

        for (int32_t j = 0; j < partCount; j++) {
            MeshPart& part = mesh.parts[j];
            part.vertexOffset = readInt32();
            part.numVertices = readInt32();
            part.startIndex = readInt32();
            part.primitiveCount = readInt32();

            Value partTag = readObject();
            if (partTag.kind != Value::Kind::Null)
                warn("mesh part has non-null tag of type '" + partTag.typeName + "' (discarded)");

            auto readSharedRef = [&]() -> int32_t {
                int32_t idx = read7BitEncodedInt();
                return (idx > 0) ? idx - 1 : -1;
            };
            part.vertexBufferIndex = readSharedRef();
            part.indexBufferIndex = readSharedRef();
            part.effectIndex = readSharedRef();
        }
    }

    model->rootBoneIndex = readBoneRef();

    // Model tag: characters/creatures carry SkinedAnimationData here.
    Value modelTag = readObject();
    switch (modelTag.kind) {
        case Value::Kind::Null:
            break;
        case Value::Kind::SkinnedAnimation:
            model->skin = modelTag.skinnedAnimation;
            break;
        default:
            warn("model has non-null tag of type '" + modelTag.typeName + "' (discarded)");
            break;
    }

    v.model = std::move(model);
    return v;
}

Value ContentReader::readTexture2D() {
    Value v;
    v.kind = Value::Kind::Texture2D;
    auto tex = std::make_shared<Texture2D>();

    tex->format = static_cast<SurfaceFormat>(readInt32());
    tex->width = readInt32();
    tex->height = readInt32();
    int32_t levelCount = readInt32();
    if (levelCount < 1 || levelCount > 16) throw XnbException("implausible mip level count");
    if (tex->width <= 0 || tex->height <= 0 || tex->width > 16384 || tex->height > 16384)
        throw XnbException("implausible texture dimensions");

    for (int32_t level = 0; level < levelCount; level++) {
        int32_t levelSize = readInt32();
        if (levelSize < 0 || levelSize > static_cast<int32_t>(1 << 28)) throw XnbException("implausible mip level size");
        Texture2DLevel lvl;
        lvl.width = std::max(tex->width >> level, 1);
        lvl.height = std::max(tex->height >> level, 1);
        lvl.data.resize(static_cast<size_t>(levelSize));
        readBytes(lvl.data.data(), static_cast<size_t>(levelSize));
        tex->levels.push_back(std::move(lvl));
    }

    v.texture = std::move(tex);
    return v;
}

Value ContentReader::readEffect() {
    Value v;
    v.kind = Value::Kind::Effect;
    auto eff = std::make_shared<Effect>();
    int32_t dataSize = readInt32();
    if (dataSize < 0 || dataSize > 1 << 26) throw XnbException("implausible effect size");
    eff->bytecode.resize(static_cast<size_t>(dataSize));
    readBytes(eff->bytecode.data(), static_cast<size_t>(dataSize));
    v.effect = std::move(eff);
    return v;
}

Value ContentReader::readTextureCube() {
    Value v;
    v.kind = Value::Kind::TextureCube;
    auto cube = std::make_shared<TextureCube>();

    cube->format = static_cast<SurfaceFormat>(readInt32());
    cube->size = readInt32();
    cube->levels = readInt32();
    if (cube->size <= 0 || cube->size > 16384) throw XnbException("implausible texture cube size");
    if (cube->levels < 1 || cube->levels > 16) throw XnbException("implausible texture cube level count");

    // Face-major: for each of the 6 faces, all mip levels in order.
    cube->faces.resize(static_cast<size_t>(cube->levels) * 6);
    for (int face = 0; face < 6; face++) {
        for (int level = 0; level < cube->levels; level++) {
            int32_t faceSize = readInt32();
            if (faceSize < 0 || faceSize > static_cast<int32_t>(1 << 28))
                throw XnbException("implausible texture cube face size");
            Texture2DLevel& lvl = cube->faces[static_cast<size_t>(face) * static_cast<size_t>(cube->levels) + level];
            int32_t dim = std::max(cube->size >> level, 1);
            lvl.width = dim;
            lvl.height = dim;
            lvl.data.resize(static_cast<size_t>(faceSize));
            readBytes(lvl.data.data(), static_cast<size_t>(faceSize));
        }
    }

    v.textureCube = std::move(cube);
    return v;
}

Value ContentReader::readBasicEffect() {
    Value v;
    v.kind = Value::Kind::BasicEffectMaterial;
    auto mat = std::make_shared<BasicEffectMaterial>();

    // External texture reference (plain length-prefixed string; empty = none).
    // Routed through resolveExternalReference so the referenced texture is
    // recorded and pulled into the load context like every other reference.
    mat->externalTexture = resolveExternalReference("Texture2D");

    mat->diffuseColor = readVector3();
    mat->emissiveColor = readVector3();
    mat->specularColor = readVector3();
    mat->specularPower = readSingle();
    mat->alpha = readSingle();
    mat->vertexColorEnabled = readBoolean();

    v.basicEffect = std::move(mat);
    return v;
}

// Classic-build skinned characters store their material as a SkinnedEffect
// shared resource. Layout decoded empirically from the 1.9.8 content
// (alien/zombie/skeleton/demon/dragon models): a texture reference string,
// an int32 (always 4 in every sample - bone weights per vertex), three
// Vector3 lighting colors, a specular power and an alpha. The game's runtime
// overwrites the specular parameters per-frame (SkinnedModelEntity
// .SetEffectParams), so only the texture and the tint matter for display.
Value ContentReader::readSkinnedEffect() {
    Value v;
    v.kind = Value::Kind::SkinnedEffectMaterial;
    auto mat = std::make_shared<SkinnedEffectMaterial>();

    // Texture reference (plain length-prefixed string; empty = none).
    mat->textureName = resolveExternalReference("Texture2D");

    mat->weightsPerVertex = readInt32();
    if (mat->weightsPerVertex < 0 || mat->weightsPerVertex > 64)
        throw XnbException("implausible skinned-effect weight count");
    mat->colorA = readVector3();
    mat->colorB = readVector3();
    mat->colorC = readVector3();
    mat->specularPower = readSingle();
    mat->alpha = readSingle();

    v.skinnedEffect = std::move(mat);
    return v;
}

Value ContentReader::readSpriteFont() {
    Value v;
    v.kind = Value::Kind::SpriteFont;
    auto font = std::make_shared<SpriteFont>();

    // Texture (objref -> Texture2D).
    Value texVal = readObject();
    if (texVal.kind == Value::Kind::Texture2D) font->texture = texVal.texture;
    else throw XnbException("SpriteFont: expected Texture2D, got something else");

    // Glyphs / cropping / character map lists (objref -> ListReader<...>).
    Value glyphs = readObject();
    if (glyphs.kind == Value::Kind::List) {
        font->glyphs.reserve(glyphs.items.size());
        for (const auto& item : glyphs.items) {
            if (item.kind != Value::Kind::Rectangle) throw XnbException("SpriteFont: glyph list item is not a Rectangle");
            font->glyphs.push_back(Rect{item.rect.x, item.rect.y, item.rect.w, item.rect.h});
        }
    }
    Value cropping = readObject();
    if (cropping.kind == Value::Kind::List) {
        font->cropping.reserve(cropping.items.size());
        for (const auto& item : cropping.items) {
            if (item.kind != Value::Kind::Rectangle) throw XnbException("SpriteFont: cropping list item is not a Rectangle");
            font->cropping.push_back(Rect{item.rect.x, item.rect.y, item.rect.w, item.rect.h});
        }
    }
    Value charMap = readObject();
    if (charMap.kind == Value::Kind::List) {
        font->charMap.reserve(charMap.items.size());
        for (const auto& item : charMap.items) {
            if (item.kind != Value::Kind::Int32) throw XnbException("SpriteFont: char map item is not a char");
            font->charMap.push_back(item.integer);
        }
    }

    font->lineSpacing = readInt32();
    font->spacing = readSingle();

    Value kerning = readObject();
    if (kerning.kind == Value::Kind::List) {
        font->kerning.reserve(kerning.items.size());
        for (const auto& item : kerning.items) {
            if (item.kind != Value::Kind::Vector3) throw XnbException("SpriteFont: kerning list item is not a Vector3");
            font->kerning.push_back(item.vec3);
        }
    }

    if (readBoolean()) font->defaultCharacter = readChar();

    v.font = std::move(font);
    return v;
}

Value ContentReader::readParticleEffect() {
    Value v;
    v.kind = Value::Kind::ParticleEffect;
    auto pe = std::make_shared<ParticleEffect>();

    // Two reference members, read as objrefs:
    //  1. ParticleBase._texturePath (string).
    //  2. The texture asset, stored as an external reference (string).
    Value pathVal = readObject();
    if (pathVal.kind == Value::Kind::String) pe->texturePath = pathVal.str;
    else if (pathVal.kind != Value::Kind::Null)
        throw XnbException("ParticleEffect: texture path is not a string");

    Value texRef = readObject();
    if (texRef.kind == Value::Kind::String) {
        pe->textureAssetRef = texRef.str;
        if (!texRef.str.empty())
            asset_.externalReferences.push_back({texRef.str, "Texture2D"});
    } else if (texRef.kind != Value::Kind::Null) {
        throw XnbException("ParticleEffect: texture reference is not a string");
    }

    // Remaining members are value types, stored inline in declaration order.
    pe->numTilesWide = readInt32();
    pe->numTilesHigh = readInt32();
    pe->firstTileToInclude = readInt32();
    pe->lastTileToInclude = readInt32();
    pe->blendMode = readInt32();
    pe->technique = readInt32();
    pe->distortionScale = readSingle();
    pe->distortionAmplitude = readSingle();
    pe->randomizeRotations = readBoolean();
    pe->particlesPerSecond = readSingle();
    pe->localSpace = readBoolean();
    pe->fadeOut = readBoolean();
    pe->emmissionTime = readInt64();
    pe->particleLifeTime = readInt64();
    pe->lifetimeVariation = readSingle();
    pe->emitterVelocitySensitivity = readSingle();
    pe->minHorizontalVelocity = readSingle();
    pe->maxHorizontalVelocity = readSingle();
    pe->minVerticalVelocity = readSingle();
    pe->maxVerticalVelocity = readSingle();
    pe->gravity = readVector3();
    pe->endVelocity = readSingle();
    pe->minColor = readColor();
    pe->maxColor = readColor();
    pe->minRotateSpeed = readSingle();
    pe->maxRotateSpeed = readSingle();
    pe->minStartSize = readSingle();
    pe->maxStartSize = readSingle();
    pe->minEndSize = readSingle();
    pe->maxEndSize = readSingle();
    pe->dieAfterEmmision = readBoolean();

    v.particleEffect = std::move(pe);
    return v;
}

Value ContentReader::readSkinnedAnimationData() {
    Value v;
    v.kind = Value::Kind::SkinnedAnimation;
    auto data = std::make_shared<SkinnedAnimationData>();

    // Base class (AnimationData) member first: the AnimationClips dictionary
    // (objref -> DictionaryReader<string, AnimationClip>).
    Value dictVal = readObject();
    if (dictVal.kind == Value::Kind::Dictionary) {
        data->clips.reserve(dictVal.pairs.size());
        for (const auto& kv : dictVal.pairs) {
            std::string name = (kv.first.kind == Value::Kind::String) ? kv.first.str : std::string();
            data->clips.emplace_back(std::move(name), kv.second.animation);
        }
    } else if (dictVal.kind != Value::Kind::Null) {
        throw XnbException("SkinedAnimationData: AnimationClips is not a dictionary");
    }

    // InverseBindPose: objref -> ArrayReader<Matrix> (u32 count + inline mats).
    Value poseVal = readObject();
    if (poseVal.kind == Value::Kind::Array) {
        data->inverseBindPose.reserve(poseVal.items.size());
        for (const auto& item : poseVal.items) {
            if (item.kind != Value::Kind::Matrix) throw XnbException("SkinedAnimationData: bind pose item is not a Matrix");
            data->inverseBindPose.push_back(item.matrix);
        }
    } else if (poseVal.kind != Value::Kind::Null) {
        throw XnbException("SkinedAnimationData: InverseBindPose is not a Matrix array");
    }

    // Skeleton: objref -> DNA.Drawing.Skeleton+Reader.
    Value skelVal = readObject();
    if (skelVal.kind == Value::Kind::Skeleton) data->skeleton = skelVal.skeleton;
    else if (skelVal.kind != Value::Kind::Null)
        throw XnbException("SkinedAnimationData: Skeleton is not a Skeleton");

    v.skinnedAnimation = std::move(data);
    return v;
}

Value ContentReader::readVertexDeclaration() {
    Value v;
    v.kind = Value::Kind::VertexDeclaration;
    auto decl = std::make_shared<VertexDeclaration>();
    decl->vertexStride = readInt32();
    int32_t elementCount = readInt32();
    if (decl->vertexStride == 0) {
        v.declaration = std::move(decl);
        return v;  // empty declaration: no elements follow
    }
    if (elementCount < 0 || elementCount > 64) throw XnbException("implausible vertex element count");
    decl->elements.reserve(static_cast<size_t>(elementCount));
    for (int32_t i = 0; i < elementCount; i++) {
        VertexElement el;
        el.offset = readInt32();
        el.format = static_cast<VertexElementFormat>(readInt32());
        el.usage = static_cast<VertexElementUsage>(readInt32());
        el.usageIndex = readInt32();
        decl->elements.push_back(el);
    }
    v.declaration = std::move(decl);
    return v;
}

Value ContentReader::readVertexBuffer() {
    Value v;
    v.kind = Value::Kind::VertexBuffer;
    auto vb = std::make_shared<VertexBuffer>();

    // ReadRawObject<VertexDeclaration>: find the VertexDeclarationReader by type.
    int declReader = findReader("VertexDeclarationReader");
    if (declReader < 0) throw XnbException("VertexBuffer without a VertexDeclarationReader in type table");
    Value declVal = readObjectByReader(declReader);
    if (!declVal.declaration) throw XnbException("VertexDeclaration read failed");
    vb->declaration = *declVal.declaration;

    uint32_t vertexCount = readUInt32();
    vb->vertexCount = vertexCount;
    if (vertexCount == 0) {
        v.vertexBuffer = std::move(vb);
        return v;
    }
    size_t dataSize = static_cast<size_t>(vertexCount) * static_cast<size_t>(vb->declaration.vertexStride);
    if (dataSize > static_cast<int32_t>(1u << 30)) throw XnbException("implausible vertex buffer size");
    vb->data.resize(dataSize);
    readBytes(vb->data.data(), dataSize);
    v.vertexBuffer = std::move(vb);
    return v;
}

Value ContentReader::readIndexBuffer() {
    Value v;
    v.kind = Value::Kind::IndexBuffer;
    auto ib = std::make_shared<IndexBuffer>();
    ib->sixteenBits = readBoolean();
    int32_t dataSize = readInt32();
    if (dataSize < 0 || dataSize > static_cast<int32_t>(1u << 30)) throw XnbException("implausible index buffer size");
    ib->data.resize(static_cast<size_t>(dataSize));
    readBytes(ib->data.data(), static_cast<size_t>(dataSize));
    v.indexBuffer = std::move(ib);
    return v;
}

// ---------------------------------------------------------------------------
// Containers
// ---------------------------------------------------------------------------
Value ContentReader::readArray() {
    Value v;
    v.kind = Value::Kind::Array;
    std::string elemType = firstGenericArg(typeReaders_[currentReaderIndex_]);
    uint32_t count = readUInt32();
    if (count > static_cast<int32_t>(1u << 28)) throw XnbException("implausible array count");

    std::string elemReaderCls = readerForType(elemType);
    bool valueTypes = !elemType.empty() && elemReaderCls != "StringReader" && isValueTypeName(elemType);

    v.items.reserve(count);
    for (uint32_t i = 0; i < count; i++) {
        if (valueTypes) {
            int r = findReader(elemReaderCls);
            if (r < 0) throw XnbException("array element reader '" + elemReaderCls + "' not in type table");
            v.items.push_back(readObjectByReader(r));
        } else {
            int32_t r = read7BitEncodedInt();
            if (r > 0) v.items.push_back(readObjectByReader(r - 1));
            else v.items.push_back(Value{});
        }
    }
    return v;
}

Value ContentReader::readList() {
    Value v;
    v.kind = Value::Kind::List;
    std::string elemType = firstGenericArg(typeReaders_[currentReaderIndex_]);
    int32_t count = readInt32();
    if (count < 0 || count > static_cast<int32_t>(1u << 28)) throw XnbException("implausible list count");

    std::string elemReaderCls = readerForType(elemType);
    bool valueTypes = !elemType.empty() && elemReaderCls != "StringReader" && isValueTypeName(elemType);

    v.items.reserve(static_cast<size_t>(count));
    for (int32_t i = 0; i < count; i++) {
        if (valueTypes) {
            int r = findReader(elemReaderCls);
            if (r < 0) throw XnbException("list element reader '" + elemReaderCls + "' not in type table");
            v.items.push_back(readObjectByReader(r));
        } else {
            int32_t r = read7BitEncodedInt();
            if (r > 0) v.items.push_back(readObjectByReader(r - 1));
            else v.items.push_back(Value{});
        }
    }
    return v;
}

Value ContentReader::readEnum() {
    Value v;
    v.kind = Value::Kind::Enum;
    std::string underType = firstGenericArg(typeReaders_[currentReaderIndex_]);
    std::string elemReaderCls = readerForType(underType);
    int r = findReader(elemReaderCls.empty() ? "Int32Reader" : elemReaderCls);
    if (r < 0) throw XnbException("enum underlying reader not found for '" + underType + "'");
    Value elem = readObjectByReader(r);
    v.integer = elem.integer;
    v.floating = elem.floating;
    return v;
}

Value ContentReader::readNullable() {
    Value v;
    bool has = readBoolean();
    if (!has) {
        v.kind = Value::Kind::Null;
        return v;
    }
    std::string elemType = firstGenericArg(typeReaders_[currentReaderIndex_]);
    int r = findReader(readerForType(elemType));
    if (r < 0) throw XnbException("nullable element reader not found for '" + elemType + "'");
    v = readObjectByReader(r);
    return v;
}

Value ContentReader::readDictionary() {
    Value v;
    v.kind = Value::Kind::Dictionary;
    auto args = genericArgs(readerTypeName(typeReaders_[currentReaderIndex_]));
    std::string elemType = args.empty() ? std::string() : bareType(args[0]);
    std::string valType = args.size() < 2 ? std::string() : bareType(args[1]);
    int32_t count = readInt32();
    if (count < 0 || count > static_cast<int32_t>(1u << 28)) throw XnbException("implausible dictionary count");

    auto readEntry = [&](bool isKey) -> Value {
        std::string t = isKey ? elemType : valType;
        std::string cls = readerForType(t);
        bool vt = !t.empty() && cls != "StringReader" && isValueTypeName(t);
        if (vt) {
            int r = findReader(cls);
            if (r < 0) throw XnbException("dictionary element reader '" + cls + "' not found");
            return readObjectByReader(r);
        }
        int32_t r = read7BitEncodedInt();
        if (r > 0) return readObjectByReader(r - 1);
        return Value{};
    };

    for (int32_t i = 0; i < count; i++) {
        Value key = readEntry(true);
        Value val = readEntry(false);
        v.pairs.emplace_back(std::move(key), std::move(val));
    }
    return v;
}

// ---------------------------------------------------------------------------
// DNA custom readers
// ---------------------------------------------------------------------------
std::string ContentReader::resolveExternalReference(const std::string& expectedType) {
    std::string path = readString();  // ReadExternalReference: always a string
    if (path.empty()) return {};      // null/empty => no reference
    asset_.externalReferences.push_back({path, expectedType});

    // Pull the referenced asset into the load context so callers (e.g. the
    // viewer) get the full dependency graph. A missing/broken reference must
    // not fail the owning asset, so failures are recorded and skipped.
    if (externalLoader_) {
        try {
            externalLoader_(path);
        } catch (const std::exception& e) {
            warn("external reference '" + path + "' (" + expectedType +
                 ") could not be loaded: " + e.what());
        }
    }
    return path;
}

Value ContentReader::readDnaEffect() {
    Value v;
    v.kind = Value::Kind::Effect;
    auto eff = std::make_shared<Effect>();

    // 1. External reference to the base Effect (bytecode asset), possibly empty.
    eff->externalRef = resolveExternalReference("Effect");

    // 2. Texture parameter bindings: name + external texture reference.
    int32_t texCount = readInt32();
    if (texCount < 0 || texCount > 10000) throw XnbException("implausible effect texture-parameter count");
    for (int32_t i = 0; i < texCount; i++) {
        EffectParameterBinding b;
        b.name = readString();
        std::string texPath = resolveExternalReference("Texture");
        if (!texPath.empty()) b.externalTexture = texPath;
        eff->parameters.push_back(std::move(b));
    }

    // 3. Value parameters: name + type byte + count + (scalar | array).
    int32_t valCount = readInt32();
    if (valCount < 0 || valCount > 100000) throw XnbException("implausible effect value-parameter count");
    for (int32_t j = 0; j < valCount; j++) {
        EffectParameterBinding b;
        b.name = readString();
        uint8_t type = readByte();
        int32_t count = readInt32();
        if (count < 0 || count > 1000000) throw XnbException("implausible effect parameter array count");

        auto readScalar = [&](EffectParameterBinding& out) {
            switch (type) {
                case 0: out.intValue = readInt32(); break;
                case 1: out.stringValue = readString(); break;
                case 2: out.boolValue = readBoolean(); break;
                case 3: out.floatValue = readSingle(); break;
                case 4: out.vec2Value = readVector2(); break;
                case 5: out.vec3Value = readVector3(); break;
                case 6: out.vec4Value = readVector4(); break;
                case 7: out.matValue = readMatrix(); break;
                default: throw XnbException("unsupported effect value type " + std::to_string(type));
            }
        };

        if (count == 0) {
            readScalar(b);
        } else {
            // Arrays: stored as repeated scalars in the binding's vector fields.
            // For the viewer we only need the first element's type info; store
            // all elements generically.
            b.arraySize = count;
            b.arrayType = static_cast<int32_t>(type);
            for (int32_t k = 0; k < count; k++) {
                EffectArrayElement el;
                switch (type) {
                    case 0: el.i = readInt32(); break;
                    case 1: el.s = readString(); break;
                    case 2: el.b = readBoolean(); break;
                    case 3: el.f = readSingle(); break;
                    case 4: el.v2 = readVector2(); break;
                    case 5: el.v3 = readVector3(); break;
                    case 6: el.v4 = readVector4(); break;
                    case 7: el.m = readMatrix(); break;
                    default: throw XnbException("unsupported effect value type " + std::to_string(type));
                }
                b.array.push_back(std::move(el));
            }
        }
        eff->parameters.push_back(std::move(b));
    }

    v.effect = std::move(eff);
    return v;
}

Value ContentReader::readAnimationClip() {
    Value v;
    v.kind = Value::Kind::AnimationClip;
    auto clip = std::make_shared<AnimationClip>();

    clip->name = readString();
    clip->frameRate = readInt32();
    clip->durationTicks = readInt64();
    int32_t boneCount = readInt32();
    if (boneCount < 0 || boneCount > 100000) throw XnbException("implausible animation bone count");

    clip->positions.resize(static_cast<size_t>(boneCount));
    clip->rotations.resize(static_cast<size_t>(boneCount));
    clip->scales.resize(static_cast<size_t>(boneCount));

    for (int32_t i = 0; i < boneCount; i++) {
        int32_t n = readInt32();
        if (n < 0 || n > 1000000) throw XnbException("implausible animation key count");
        clip->positions[i].resize(static_cast<size_t>(n));
        for (int32_t k = 0; k < n; k++) clip->positions[i][k] = readVector3();

        n = readInt32();
        if (n < 0 || n > 1000000) throw XnbException("implausible animation key count");
        clip->rotations[i].resize(static_cast<size_t>(n));
        for (int32_t k = 0; k < n; k++) clip->rotations[i][k] = readQuaternion();

        n = readInt32();
        if (n < 0 || n > 1000000) throw XnbException("implausible animation key count");
        clip->scales[i].resize(static_cast<size_t>(n));
        for (int32_t k = 0; k < n; k++) clip->scales[i][k] = readVector3();
    }

    v.animation = std::move(clip);
    return v;
}

Value ContentReader::readSkeleton() {
    Value v;
    v.kind = Value::Kind::Skeleton;
    auto skel = std::make_shared<Skeleton>();
    int32_t count = readInt32();
    if (count < 0 || count > 100000) throw XnbException("implausible skeleton bone count");
    skel->bones.resize(static_cast<size_t>(count));
    for (int32_t i = 0; i < count; i++) {
        skel->bones[i].name = readString();
        skel->bones[i].parentIndex = readInt32();
        skel->bones[i].transform = readMatrix();
    }
    v.skeleton = std::move(skel);
    return v;
}

Value ContentReader::readSpriteManager() {
    Value v;
    v.kind = Value::Kind::SpriteManager;
    auto sm = std::make_shared<SpriteManager>();

    Value texVal = readObject();
    if (texVal.kind == Value::Kind::Texture2D) sm->texture = texVal.texture;
    else throw XnbException("SpriteManager: expected Texture2D, got something else");

    int32_t count = readInt32();
    if (count < 0 || count > 100000) throw XnbException("implausible sprite count");
    sm->sprites.reserve(static_cast<size_t>(count));
    for (int32_t i = 0; i < count; i++) {
        Sprite s;
        s.name = readString();
        s.x = readInt32(); s.y = readInt32(); s.w = readInt32(); s.h = readInt32();
        sm->sprites.push_back(std::move(s));
    }

    v.spriteManager = std::move(sm);
    return v;
}

// ---------------------------------------------------------------------------
// Asset-level entry point
// ---------------------------------------------------------------------------
void ContentReader::readSharedResources() {
    // sharedResourceCount was consumed by readAsset; parse each shared object.
}

std::vector<std::string> ContentReader::readTypeTableOnly() {
    readTypeTable();
    return typeReaders_;
}

ParsedAsset ContentReader::readAsset() {
    asset_.assetName = assetName_;
    readTypeTable();

    int32_t sharedResourceCount = read7BitEncodedInt();
    if (sharedResourceCount < 0 || sharedResourceCount > 100000)
        throw XnbException("implausible shared-resource count");

    // Primary object
    Value primary = readObject();
    asset_.readerType = primary.typeName;

    switch (primary.kind) {
        case Value::Kind::Model: asset_.model = *primary.model; break;
        case Value::Kind::Texture2D: asset_.texture = *primary.texture; break;
        case Value::Kind::TextureCube: asset_.textureCube = *primary.textureCube; break;
        case Value::Kind::Effect: asset_.effect = *primary.effect; break;
        case Value::Kind::AnimationClip: asset_.animation = *primary.animation; break;
        case Value::Kind::SpriteManager: asset_.spriteManager = *primary.spriteManager; break;
        case Value::Kind::SpriteFont: asset_.font = *primary.font; break;
        case Value::Kind::ParticleEffect: asset_.particleEffect = *primary.particleEffect; break;
        case Value::Kind::SkinnedAnimation: asset_.skinnedAnimation = *primary.skinnedAnimation; break;
        case Value::Kind::Array: {
            // ArrayReader<Texture> primary objects (Terrain/Textures.xnb):
            // collect the texture slots in file order; null slots stay null.
            for (const auto& item : primary.items)
                if (item.kind == Value::Kind::Texture2D) asset_.textureArray.push_back(item.texture);
            break;
        }
        case Value::Kind::Null: break;
        default:
            warn("primary object is kind " + std::to_string(static_cast<int>(primary.kind)) +
                 " (" + primary.typeName + ") - not extracted");
            break;
    }

    // Shared resources
    for (int32_t i = 0; i < sharedResourceCount; i++) {
        Value sv = readObject();
        SharedResource sr;
        switch (sv.kind) {
            case Value::Kind::VertexBuffer: sr.value = sv.vertexBuffer; break;
            case Value::Kind::IndexBuffer: sr.value = sv.indexBuffer; break;
            case Value::Kind::Effect: sr.value = sv.effect; break;
            case Value::Kind::BasicEffectMaterial: sr.value = sv.basicEffect; break;
            case Value::Kind::SkinnedEffectMaterial: sr.value = sv.skinnedEffect; break;
            default:
                warn("shared resource #" + std::to_string(i) + " has unsupported type '" + sv.typeName + "'");
                continue;
        }
        sr.typeName = sv.typeName;
        asset_.sharedResources.push_back(std::move(sr));
    }

    asset_.warnings = warnings_;
    return asset_;
}

}  // namespace cmz
