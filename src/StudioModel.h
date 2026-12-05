#pragma once

#include <string>
#include <vector>
#include <cstdint>
#include <glad/glad.h>
#include <glm/glm.hpp>

struct Matrix3x4 {
    float mat[4][3]; // mat[col][row] - basis vectors mat[0]=Fwd, mat[1]=Right, mat[2]=Up, mat[3]=Origin

    Matrix3x4() {
        Identity();
    }

    void Identity() {
        mat[0][0] = 1.0f; mat[0][1] = 0.0f; mat[0][2] = 0.0f;
        mat[1][0] = 0.0f; mat[1][1] = 1.0f; mat[1][2] = 0.0f;
        mat[2][0] = 0.0f; mat[2][1] = 0.0f; mat[2][2] = 1.0f;
        mat[3][0] = 0.0f; mat[3][1] = 0.0f; mat[3][2] = 0.0f;
    }

    Matrix3x4(const float origin[3], const float q[4]) {
        mat[0][0] = 1.0f - 2.0f * (q[1] * q[1] + q[2] * q[2]);
        mat[1][0] = 2.0f * (q[0] * q[1] - q[2] * q[3]);
        mat[2][0] = 2.0f * (q[0] * q[2] + q[1] * q[3]);
        mat[3][0] = origin[0];

        mat[0][1] = 2.0f * (q[0] * q[1] + q[2] * q[3]);
        mat[1][1] = 1.0f - 2.0f * (q[0] * q[0] + q[2] * q[2]);
        mat[2][1] = 2.0f * (q[1] * q[2] - q[0] * q[3]);
        mat[3][1] = origin[1];

        mat[0][2] = 2.0f * (q[0] * q[2] - q[1] * q[3]);
        mat[1][2] = 2.0f * (q[1] * q[2] + q[0] * q[3]);
        mat[2][2] = 1.0f - 2.0f * (q[0] * q[0] + q[1] * q[1]);
        mat[3][2] = origin[2];
    }

    inline glm::vec3 VectorTransform(const glm::vec3& v) const {
        return glm::vec3(
            v.x * mat[0][0] + v.y * mat[1][0] + v.z * mat[2][0] + mat[3][0],
            v.x * mat[0][1] + v.y * mat[1][1] + v.z * mat[2][1] + mat[3][1],
            v.x * mat[0][2] + v.y * mat[1][2] + v.z * mat[2][2] + mat[3][2]
        );
    }

    inline glm::vec3 VectorRotate(const glm::vec3& v) const {
        return glm::vec3(
            v.x * mat[0][0] + v.y * mat[1][0] + v.z * mat[2][0],
            v.x * mat[0][1] + v.y * mat[1][1] + v.z * mat[2][1],
            v.x * mat[0][2] + v.y * mat[1][2] + v.z * mat[2][2]
        );
    }

    inline Matrix3x4 ConcatTransforms(const Matrix3x4& mat2) const {
        Matrix3x4 out;
        for (int r = 0; r < 3; ++r) {
            out.mat[0][r] = mat[0][r] * mat2.mat[0][0] + mat[1][r] * mat2.mat[0][1] + mat[2][r] * mat2.mat[0][2];
            out.mat[1][r] = mat[0][r] * mat2.mat[1][0] + mat[1][r] * mat2.mat[1][1] + mat[2][r] * mat2.mat[1][2];
            out.mat[2][r] = mat[0][r] * mat2.mat[2][0] + mat[1][r] * mat2.mat[2][1] + mat[2][r] * mat2.mat[2][2];
            out.mat[3][r] = mat[0][r] * mat2.mat[3][0] + mat[1][r] * mat2.mat[3][1] + mat[2][r] * mat2.mat[3][2] + mat[3][r];
        }
        return out;
    }
};

struct StudioBoneWeight {
    uint8_t weight[4] = {255, 0, 0, 0};
    int8_t bone[4] = {-1, -1, -1, -1};
};

struct StudioSequenceInfo {
    std::string name;
    float fps = 30.0f;
    int numFrames = 1;
    int flags = 0;
    int animIndex = 0;
    int seqGroup = 0;
    glm::vec3 bbMin = glm::vec3(0.0f);
    glm::vec3 bbMax = glm::vec3(0.0f);
};

struct StudioBoneInfo {
    std::string name;
    int parent = -1;
    int flags = 0;
    int boneController[6] = {-1, -1, -1, -1, -1, -1};
    float value[6] = {0.0f};
    float scale[6] = {0.0f};
};

struct StudioSubmodelInfo {
    std::string name;
    int numVerts = 0;
    int numTris = 0;
    std::vector<int> submeshIndices;
};

struct StudioBodypartInfo {
    std::string name;
    int numModels = 0;
    int base = 1;
    int currentSubmodel = 0;
    std::vector<StudioSubmodelInfo> submodels;
};

struct StudioSubmeshGPU {
    GLuint vao = 0;
    GLuint vbo = 0;
    GLuint ebo = 0;
    GLsizei indexCount = 0;
    int skinref = 0;
    int textureIndex = 0;
    std::string textureName;
    GLuint defaultTexture = 0;
    int textureWidth = 0;
    int textureHeight = 0;
    int numTris = 0;
    std::string modelName;
    std::string bodypartName;
    int bodypartIndex = 0;
    int submodelIndex = 0;
    bool active = true;

    // Base mesh data for skeletal skinning
    std::vector<glm::vec3> basePositions;
    std::vector<glm::vec3> baseNormals;
    std::vector<glm::vec2> uvs;
    std::vector<uint8_t> vertBones;
    std::vector<uint8_t> normBones;

    // Bone weights for models with STUDIO_HAS_BONEWEIGHTS
    std::vector<StudioBoneWeight> vertWeights;
    std::vector<StudioBoneWeight> normWeights;
    bool hasWeights = false;

    // Interleaved CPU skinned vertex buffer: [pos(3), norm(3), uv(2)]
    std::vector<float> animatedVertices;

    void updateSkin(const std::vector<Matrix3x4>& boneTransforms,
                    const std::vector<Matrix3x4>& worldTransforms,
                    const glm::mat4& orientMat);
    void updateSkinUnweighted(const std::vector<Matrix3x4>& finalBoneTransforms);
    void updateSkinWeighted(const std::vector<Matrix3x4>& finalWorldTransforms);
    void draw() const;
    void release();
};

struct StudioModelData {
    std::string filePath;
    std::string name;
    int numBones = 0;
    int numBodyparts = 0;
    int numTextures = 0;
    int numSkins = 0;
    int currentSkin = 0;

    glm::vec3 boundsMin = glm::vec3(0.0f);
    glm::vec3 boundsMax = glm::vec3(0.0f);
    glm::vec3 center = glm::vec3(0.0f);
    float maxDimension = 1.0f;
    int totalVertices = 0;
    int totalTriangles = 0;

    std::vector<StudioSubmeshGPU> submeshes;
    std::vector<StudioBodypartInfo> bodyparts;
    std::vector<std::string> textureNames;
    std::vector<GLuint> loadedTextures;

    // Skeletal animation data
    std::vector<uint8_t> modelFileBuffer;
    std::vector<StudioBoneInfo> bones;
    std::vector<StudioSequenceInfo> sequences;

    // Bone weighting & pose-to-bone bind matrices
    bool hasBoneInfo = false;
    bool hasBoneWeights = false;
    std::vector<Matrix3x4> poseToBone;
    mutable std::vector<Matrix3x4> worldTransforms;

    // Pre-allocated bone transform buffers for animation playback (avoids re-allocation per frame)
    mutable std::vector<Matrix3x4> cachedBoneTransforms;
    mutable std::vector<Matrix3x4> cachedWorldTransforms;
    mutable std::vector<Matrix3x4> finalBoneTransforms;
    mutable std::vector<Matrix3x4> finalWorldTransforms;

    // Animation playback state
    int currentSequence = 0;
    float currentFrame = 0.0f;
    bool isPlaying = true;
    bool isLooping = true;
    float playbackSpeed = 1.0f;

    int lastPosedSequence = -1;
    float lastPosedFrame = -9999.0f;

    // Orientation matrix (GoldSrc +X forward, +Y left, +Z up -> OpenGL +X right, +Y up, +Z towards viewer)
    glm::mat4 orientMat = glm::mat4(1.0f);
    Matrix3x4 orient3x4;

    bool loaded = false;

    void setSequence(int seqIndex);
    void updateAnimation(float deltaTime);
    void evaluateBones(int seqIndex, float frameTime,
                       std::vector<Matrix3x4>& outBoneTransforms,
                       std::vector<Matrix3x4>& outWorldTransforms) const;
    void applyPose(int seqIndex, float frameTime, bool force = false);
    void setBodygroup(int bodypartIndex, int submodelIndex);
    int getBodygroup(int bodypartIndex) const;
    void setBody(int body);
    void recalculateActiveStats();
    void release();
};

bool LoadStudioModel(const std::string& filepath, StudioModelData& outModel);
std::string OpenFileDialogMDL();
