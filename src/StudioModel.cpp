#include "StudioModel.h"

#include <fstream>
#include <iostream>
#include <cmath>
#include <cstring>
#include <algorithm>
#include <filesystem>
#include <glm/gtc/matrix_transform.hpp>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#undef APIENTRY
#include <windows.h>
#include <commdlg.h>
#endif

namespace fs = std::filesystem;

#pragma pack(push, 1)

constexpr int32_t STUDIO_ID = 0x54534449; // "IDST"
constexpr int32_t STUDIO_VERSION = 10;
constexpr int32_t STUDIO_HAS_BONEINFO = 1 << 30;    // 0x40000000
constexpr int32_t STUDIO_HAS_BONEWEIGHTS = 1 << 31; // 0x80000000

struct StudioBoneInfoBlock {
    float poseToBone[3][4];
    float qAlignment[4];
    int32_t proctype;
    int32_t procindex;
    float quat[4];
    int32_t reserved[10];
};

struct StudioHeader {
    int32_t id;
    int32_t version;
    char name[64];
    int32_t length;
    float eyeposition[3];
    float min[3];
    float max[3];
    float bbmin[3];
    float bbmax[3];
    int32_t flags;
    int32_t numbones;
    int32_t boneindex;
    int32_t numbonecontrollers;
    int32_t bonecontrollerindex;
    int32_t numhitboxes;
    int32_t hitboxindex;
    int32_t numseq;
    int32_t seqindex;
    int32_t numseqgroups;
    int32_t seqgroupindex;
    int32_t numtextures;
    int32_t textureindex;
    int32_t texturedataindex;
    int32_t numskinref;
    int32_t numskinfamilies;
    int32_t skinindex;
    int32_t numbodyparts;
    int32_t bodypartindex;
    int32_t numattachments;
    int32_t attachmentindex;
    int32_t soundtable;
    int32_t soundindex;
    int32_t soundgroups;
    int32_t soundgroupindex;
    int32_t numtransitions;
    int32_t transitionindex;
};

struct StudioBone {
    char name[32];
    int32_t parent;
    int32_t flags;
    int32_t bonecontroller[6];
    float value[6];
    float scale[6];
};

struct StudioSequence {
    char label[32];
    float fps;
    int32_t flags;
    int32_t activity;
    int32_t actweight;
    int32_t numevents;
    int32_t eventindex;
    int32_t numframes;
    int32_t numpivots;
    int32_t pivotindex;
    int32_t motiontype;
    int32_t motionbone;
    float linearmovement[3];
    int32_t automoveposindex;
    int32_t automoveangleindex;
    float bbmin[3];
    float bbmax[3];
    int32_t numblends;
    int32_t animindex;
    int32_t blendtype[2];
    float blendstart[2];
    float blendend[2];
    int32_t blendparent;
    int32_t seqgroup;
    int32_t entrynode;
    int32_t exitnode;
    int32_t nodeflags;
    int32_t nextseq;
};

struct StudioTexture {
    char name[64];
    int32_t flags;
    int32_t width;
    int32_t height;
    int32_t index;
};

struct StudioBodypart {
    char name[64];
    int32_t nummodels;
    int32_t base;
    int32_t modelindex;
};

struct StudioModelHeader {
    char name[64];
    int32_t type;
    float boundingradius;
    int32_t nummesh;
    int32_t meshindex;
    int32_t numverts;
    int32_t vertinfoindex;
    int32_t vertindex;
    int32_t numnorms;
    int32_t norminfoindex;
    int32_t normindex;
    int32_t blendvertinfoindex;
    int32_t blendnorminfoindex;
};

struct StudioMeshHeader {
    int32_t numtris;
    int32_t triindex;
    int32_t skinref;
    int32_t numnorms;
    int32_t normindex;
};

#pragma pack(pop)

// Half-precision float (float16) unpacker for $freecoords / $cliptotextures
static inline float HalfToFloat(uint16_t h) {
    const uint32_t sign = (h >> 15) & 0x0001;
    uint32_t exp        = (h >> 10) & 0x001f;
    uint32_t mant       = h & 0x03ff;

    uint32_t f;
    if (exp == 0) {
        if (mant == 0) {
            f = sign << 31;
        } else {
            while (!(mant & 0x0400)) {
                mant <<= 1;
                exp--;
            }
            exp++;
            mant &= ~0x0400;
            f = (sign << 31) | ((exp + (127 - 15)) << 23) | (mant << 13);
        }
    } else if (exp == 31) {
        f = (sign << 31) | (0xff << 23) | (mant << 13);
    } else {
        f = (sign << 31) | ((exp + (127 - 15)) << 23) | (mant << 13);
    }

    float result;
    std::memcpy(&result, &f, sizeof(float));
    return result;
}

static bool ReadBinaryFile(const std::string& path, std::vector<uint8_t>& buffer) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) return false;
    const std::streamsize size = file.tellg();
    if (size <= 0) return false;
    buffer.resize(static_cast<std::size_t>(size));
    file.seekg(0, std::ios::beg);
    if (!file.read(reinterpret_cast<char*>(buffer.data()), size)) return false;
    return true;
}

// GoldSrc Radian Euler (YZX) -> Quaternion [x, y, z, w]
// Matches XashNT / Mt2031 mathlib.cpp AngleQuaternion(const Radian &angles, Vector4D &quat)
static void AngleQuaternion(const float angles[3], float q[4]) {
    const float angle_z = angles[2]; // Z -> yaw
    const float sy = std::sin(angle_z * 0.5f);
    const float cy = std::cos(angle_z * 0.5f);

    const float angle_y = angles[1]; // Y -> pitch
    const float sp = std::sin(angle_y * 0.5f);
    const float cp = std::cos(angle_y * 0.5f);

    const float angle_x = angles[0]; // X -> roll
    const float sr = std::sin(angle_x * 0.5f);
    const float cr = std::cos(angle_x * 0.5f);

    const float srXcp = sr * cp;
    const float crXsp = cr * sp;
    const float crXcp = cr * cp;
    const float srXsp = sr * sp;

    q[0] = srXcp * cy - crXsp * sy; // x
    q[1] = crXsp * cy + srXcp * sy; // y
    q[2] = crXcp * sy - srXsp * cy; // z
    q[3] = crXcp * cy + srXsp * sy; // w
}

static void QuaternionAlign(const float p[4], const float q[4], float qt[4]) {
    float a = 0.0f;
    float b = 0.0f;
    for (int i = 0; i < 4; ++i) {
        a += (p[i] - q[i]) * (p[i] - q[i]);
        b += (p[i] + q[i]) * (p[i] + q[i]);
    }
    if (a > b) {
        for (int i = 0; i < 4; ++i) qt[i] = -q[i];
    } else {
        for (int i = 0; i < 4; ++i) qt[i] = q[i];
    }
}

// Normalized linear interpolation between quaternions (NLERP with alignment, matches XashNT QuaternionBlend)
static void QuaternionBlend(const float p[4], const float q[4], float t, float qt[4]) {
    float q2[4];
    QuaternionAlign(p, q, q2);
    const float sclp = 1.0f - t;
    const float sclq = t;
    float lenSq = 0.0f;
    for (int i = 0; i < 4; ++i) {
        qt[i] = sclp * p[i] + sclq * q2[i];
        lenSq += qt[i] * qt[i];
    }
    if (lenSq > 0.000001f) {
        const float invLen = 1.0f / std::sqrt(lenSq);
        for (int i = 0; i < 4; ++i) qt[i] *= invLen;
    }
}

// Decode compressed Half-Life RLE bone position channel
static void StudioCalcBonePosition(int frame, float s, const StudioBoneInfo& bone,
                                   const uint8_t* pAnimData, std::size_t animDataSize, float* pos) {
    const uint16_t* offsets = reinterpret_cast<const uint16_t*>(pAnimData);

    for (int j = 0; j < 3; ++j) {
        pos[j] = bone.value[j];
        if (offsets[j] != 0) {
            const std::size_t off = static_cast<std::size_t>(offsets[j]);
            if (off < animDataSize) {
                const uint8_t* pVal = pAnimData + off;
                int k = frame;
                while (pVal + 2 <= pAnimData + animDataSize) {
                    const uint8_t valid = pVal[0];
                    const uint8_t total = pVal[1];
                    if (total <= k) {
                        k -= total;
                        pVal += (valid + 1) * 2;
                    } else {
                        break;
                    }
                }
                if (pVal + 2 <= pAnimData + animDataSize) {
                    const uint8_t valid = pVal[0];
                    const uint8_t total = pVal[1];
                    const int16_t* pInt16 = reinterpret_cast<const int16_t*>(pVal);
                    float v1 = 0.0f;
                    float v2 = 0.0f;
                    if (valid > k) {
                        v1 = static_cast<float>(pInt16[k + 1]);
                        if (valid > k + 1) {
                            v2 = static_cast<float>(pInt16[k + 2]);
                        } else {
                            if (total > k + 1) v2 = v1;
                            else if (pVal + (valid + 2) * 2 <= pAnimData + animDataSize) {
                                v2 = static_cast<float>(pInt16[valid + 2]);
                            } else {
                                v2 = v1;
                            }
                        }
                    } else {
                        v1 = static_cast<float>(pInt16[valid]);
                        if (total > k + 1) v2 = v1;
                        else if (pVal + (valid + 2) * 2 <= pAnimData + animDataSize) {
                            v2 = static_cast<float>(pInt16[valid + 2]);
                        } else {
                            v2 = v1;
                        }
                    }
                    pos[j] += (v1 + s * (v2 - v1)) * bone.scale[j];
                }
            }
        }
    }
}

// Decode compressed Half-Life RLE bone rotation channel
static void StudioCalcBoneQuaternion(int frame, float s, const StudioBoneInfo& bone,
                                     const uint8_t* pAnimData, std::size_t animDataSize, float* q) {
    const uint16_t* offsets = reinterpret_cast<const uint16_t*>(pAnimData);
    float angle1[3];
    float angle2[3];

    for (int j = 0; j < 3; ++j) {
        if (offsets[j + 3] == 0) {
            angle1[j] = angle2[j] = bone.value[j + 3];
        } else {
            const std::size_t off = static_cast<std::size_t>(offsets[j + 3]);
            if (off < animDataSize) {
                const uint8_t* pVal = pAnimData + off;
                int k = frame;
                while (pVal + 2 <= pAnimData + animDataSize) {
                    const uint8_t valid = pVal[0];
                    const uint8_t total = pVal[1];
                    if (total <= k) {
                        k -= total;
                        pVal += (valid + 1) * 2;
                    } else {
                        break;
                    }
                }
                if (pVal + 2 <= pAnimData + animDataSize) {
                    const uint8_t valid = pVal[0];
                    const uint8_t total = pVal[1];
                    const int16_t* pInt16 = reinterpret_cast<const int16_t*>(pVal);
                    if (valid > k) {
                        angle1[j] = static_cast<float>(pInt16[k + 1]);
                        if (valid > k + 1) {
                            angle2[j] = static_cast<float>(pInt16[k + 2]);
                        } else {
                            if (total > k + 1) angle2[j] = angle1[j];
                            else if (pVal + (valid + 2) * 2 <= pAnimData + animDataSize) {
                                angle2[j] = static_cast<float>(pInt16[valid + 2]);
                            } else {
                                angle2[j] = angle1[j];
                            }
                        }
                    } else {
                        angle1[j] = static_cast<float>(pInt16[valid]);
                        if (total > k + 1) angle2[j] = angle1[j];
                        else if (pVal + (valid + 2) * 2 <= pAnimData + animDataSize) {
                            angle2[j] = static_cast<float>(pInt16[valid + 2]);
                        } else {
                            angle2[j] = angle1[j];
                        }
                    }
                    angle1[j] = bone.value[j + 3] + angle1[j] * bone.scale[j + 3];
                    angle2[j] = bone.value[j + 3] + angle2[j] * bone.scale[j + 3];
                } else {
                    angle1[j] = angle2[j] = bone.value[j + 3];
                }
            } else {
                angle1[j] = angle2[j] = bone.value[j + 3];
            }
        }
    }

    if (s > 0.001f && (std::abs(angle1[0] - angle2[0]) > 0.0001f ||
                       std::abs(angle1[1] - angle2[1]) > 0.0001f ||
                       std::abs(angle1[2] - angle2[2]) > 0.0001f))
    {
        float q1[4], q2[4];
        AngleQuaternion(angle1, q1);
        AngleQuaternion(angle2, q2);
        QuaternionBlend(q1, q2, s, q);
    } else {
        AngleQuaternion(angle1, q);
    }
}

void StudioSubmeshGPU::draw() const {
    if (vao == 0 || indexCount == 0) return;
    glBindVertexArray(vao);
    glDrawElements(GL_TRIANGLES, indexCount, GL_UNSIGNED_INT, nullptr);
    glBindVertexArray(0);
}

void StudioSubmeshGPU::release() {
    if (ebo) glDeleteBuffers(1, &ebo);
    if (vbo) glDeleteBuffers(1, &vbo);
    if (vao) glDeleteVertexArrays(1, &vao);
    vao = vbo = ebo = 0;
    indexCount = 0;

    basePositions.clear();
    baseNormals.clear();
    uvs.clear();
    vertBones.clear();
    normBones.clear();
    vertWeights.clear();
    normWeights.clear();
    hasWeights = false;
    animatedVertices.clear();
}

void StudioSubmeshGPU::updateSkinUnweighted(const std::vector<Matrix3x4>& boneTransforms) {
    const std::size_t vertCount = basePositions.size();
    if (vertCount == 0 || vbo == 0) return;

    if (animatedVertices.size() != vertCount * 8) {
        animatedVertices.resize(vertCount * 8);
    }

    const glm::vec3* pPos = basePositions.data();
    const glm::vec3* pNorm = baseNormals.data();
    const glm::vec2* pUV = uvs.data();
    const uint8_t* pVBone = vertBones.data();
    const uint8_t* pNBone = normBones.data();
    float* pDst = animatedVertices.data();

    const std::size_t numBones = boneTransforms.size();
    const Matrix3x4* pBones = boneTransforms.data();
    static const Matrix3x4 s_identity;

    for (std::size_t i = 0; i < vertCount; ++i) {
        const uint8_t bId = pVBone[i];
        const Matrix3x4& bm = (bId < numBones) ? pBones[bId] : s_identity;

        const glm::vec3& v = pPos[i];
        pDst[0] = v.x * bm.mat[0][0] + v.y * bm.mat[1][0] + v.z * bm.mat[2][0] + bm.mat[3][0];
        pDst[1] = v.x * bm.mat[0][1] + v.y * bm.mat[1][1] + v.z * bm.mat[2][1] + bm.mat[3][1];
        pDst[2] = v.x * bm.mat[0][2] + v.y * bm.mat[1][2] + v.z * bm.mat[2][2] + bm.mat[3][2];

        const uint8_t nbId = pNBone[i];
        const Matrix3x4& nbm = (nbId == bId) ? bm : ((nbId < numBones) ? pBones[nbId] : s_identity);
        const glm::vec3& n = pNorm[i];
        pDst[3] = n.x * nbm.mat[0][0] + n.y * nbm.mat[1][0] + n.z * nbm.mat[2][0];
        pDst[4] = n.x * nbm.mat[0][1] + n.y * nbm.mat[1][1] + n.z * nbm.mat[2][1];
        pDst[5] = n.x * nbm.mat[0][2] + n.y * nbm.mat[1][2] + n.z * nbm.mat[2][2];

        pDst[6] = pUV[i].x;
        pDst[7] = pUV[i].y;

        pDst += 8;
    }

    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(animatedVertices.size() * sizeof(float)), animatedVertices.data(), GL_STREAM_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void StudioSubmeshGPU::updateSkinWeighted(const std::vector<Matrix3x4>& worldTransforms) {
    const std::size_t vertCount = basePositions.size();
    if (vertCount == 0 || vbo == 0) return;

    if (vertWeights.empty()) {
        updateSkinUnweighted(worldTransforms);
        return;
    }

    if (animatedVertices.size() != vertCount * 8) {
        animatedVertices.resize(vertCount * 8);
    }

    const glm::vec3* pPos = basePositions.data();
    const glm::vec3* pNorm = baseNormals.data();
    const glm::vec2* pUV = uvs.data();
    const StudioBoneWeight* pVWeight = vertWeights.data();
    const StudioBoneWeight* pNWeight = normWeights.empty() ? nullptr : normWeights.data();
    const uint8_t* pVBone = vertBones.data();
    const uint8_t* pNBone = normBones.data();
    float* pDst = animatedVertices.data();

    const std::size_t numBones = worldTransforms.size();
    const Matrix3x4* pBones = worldTransforms.data();
    static const Matrix3x4 s_identity;

    for (std::size_t i = 0; i < vertCount; ++i) {
        const StudioBoneWeight& bw = pVWeight[i];
        const glm::vec3& v = pPos[i];
        const glm::vec3& n = pNorm[i];

        // Fast-path for single bone weight (most common case)
        if (bw.weight[1] == 0 || bw.bone[1] < 0) {
            const int b = bw.bone[0];
            const Matrix3x4& bm = (b >= 0 && b < static_cast<int>(numBones)) ? pBones[b] : s_identity;

            pDst[0] = v.x * bm.mat[0][0] + v.y * bm.mat[1][0] + v.z * bm.mat[2][0] + bm.mat[3][0];
            pDst[1] = v.x * bm.mat[0][1] + v.y * bm.mat[1][1] + v.z * bm.mat[2][1] + bm.mat[3][1];
            pDst[2] = v.x * bm.mat[0][2] + v.y * bm.mat[1][2] + v.z * bm.mat[2][2] + bm.mat[3][2];

            const StudioBoneWeight& nw = pNWeight ? pNWeight[i] : bw;
            if (pNWeight && (nw.weight[1] != 0 && nw.bone[1] >= 0)) {
                float nx = 0.0f, ny = 0.0f, nz = 0.0f;
                for (int k = 0; k < 4; ++k) {
                    const uint8_t wByte = nw.weight[k];
                    if (wByte == 0) break;
                    const int nb = nw.bone[k];
                    if (nb >= 0 && nb < static_cast<int>(numBones)) {
                        const float w = static_cast<float>(wByte) * (1.0f / 255.0f);
                        const Matrix3x4& nbm = pBones[nb];
                        nx += (n.x * nbm.mat[0][0] + n.y * nbm.mat[1][0] + n.z * nbm.mat[2][0]) * w;
                        ny += (n.x * nbm.mat[0][1] + n.y * nbm.mat[1][1] + n.z * nbm.mat[2][1]) * w;
                        nz += (n.x * nbm.mat[0][2] + n.y * nbm.mat[1][2] + n.z * nbm.mat[2][2]) * w;
                    }
                }
                const float lenSq = nx * nx + ny * ny + nz * nz;
                if (lenSq > 0.000001f) {
                    const float invLen = 1.0f / std::sqrt(lenSq);
                    nx *= invLen; ny *= invLen; nz *= invLen;
                }
                pDst[3] = nx; pDst[4] = ny; pDst[5] = nz;
            } else {
                const int nb = nw.bone[0];
                const Matrix3x4& nbm = (nb == b) ? bm : ((nb >= 0 && nb < static_cast<int>(numBones)) ? pBones[nb] : s_identity);
                pDst[3] = n.x * nbm.mat[0][0] + n.y * nbm.mat[1][0] + n.z * nbm.mat[2][0];
                pDst[4] = n.x * nbm.mat[0][1] + n.y * nbm.mat[1][1] + n.z * nbm.mat[2][1];
                pDst[5] = n.x * nbm.mat[0][2] + n.y * nbm.mat[1][2] + n.z * nbm.mat[2][2];
            }
        } else {
            // Multi-bone blended vertex
            float px = 0.0f, py = 0.0f, pz = 0.0f;
            int activeVertCount = 0;

            for (int k = 0; k < 4; ++k) {
                const uint8_t wByte = bw.weight[k];
                if (wByte == 0) break;
                const int b = bw.bone[k];
                if (b >= 0 && b < static_cast<int>(numBones)) {
                    activeVertCount++;
                    const float w = static_cast<float>(wByte) * (1.0f / 255.0f);
                    const Matrix3x4& bm = pBones[b];
                    px += (v.x * bm.mat[0][0] + v.y * bm.mat[1][0] + v.z * bm.mat[2][0] + bm.mat[3][0]) * w;
                    py += (v.x * bm.mat[0][1] + v.y * bm.mat[1][1] + v.z * bm.mat[2][1] + bm.mat[3][1]) * w;
                    pz += (v.x * bm.mat[0][2] + v.y * bm.mat[1][2] + v.z * bm.mat[2][2] + bm.mat[3][2]) * w;
                }
            }

            if (activeVertCount == 0) {
                const uint8_t bId = pVBone[i];
                if (bId < numBones) {
                    const Matrix3x4& bm = pBones[bId];
                    px = v.x * bm.mat[0][0] + v.y * bm.mat[1][0] + v.z * bm.mat[2][0] + bm.mat[3][0];
                    py = v.x * bm.mat[0][1] + v.y * bm.mat[1][1] + v.z * bm.mat[2][1] + bm.mat[3][1];
                    pz = v.x * bm.mat[0][2] + v.y * bm.mat[1][2] + v.z * bm.mat[2][2] + bm.mat[3][2];
                } else {
                    px = v.x; py = v.y; pz = v.z;
                }
            }

            pDst[0] = px;
            pDst[1] = py;
            pDst[2] = pz;

            // Multi-bone normal
            const StudioBoneWeight& nw = pNWeight ? pNWeight[i] : bw;
            float nx = 0.0f, ny = 0.0f, nz = 0.0f;
            int activeNormCount = 0;

            for (int k = 0; k < 4; ++k) {
                const uint8_t wByte = nw.weight[k];
                if (wByte == 0) break;
                const int nb = nw.bone[k];
                if (nb >= 0 && nb < static_cast<int>(numBones)) {
                    activeNormCount++;
                    const float w = static_cast<float>(wByte) * (1.0f / 255.0f);
                    const Matrix3x4& nbm = pBones[nb];
                    nx += (n.x * nbm.mat[0][0] + n.y * nbm.mat[1][0] + n.z * nbm.mat[2][0]) * w;
                    ny += (n.x * nbm.mat[0][1] + n.y * nbm.mat[1][1] + n.z * nbm.mat[2][1]) * w;
                    nz += (n.x * nbm.mat[0][2] + n.y * nbm.mat[1][2] + n.z * nbm.mat[2][2]) * w;
                }
            }

            if (activeNormCount == 0) {
                const uint8_t nbId = pNBone[i];
                if (nbId < numBones) {
                    const Matrix3x4& nbm = pBones[nbId];
                    nx = n.x * nbm.mat[0][0] + n.y * nbm.mat[1][0] + n.z * nbm.mat[2][0];
                    ny = n.x * nbm.mat[0][1] + n.y * nbm.mat[1][1] + n.z * nbm.mat[2][1];
                    nz = n.x * nbm.mat[0][2] + n.y * nbm.mat[1][2] + n.z * nbm.mat[2][2];
                } else {
                    nx = n.x; ny = n.y; nz = n.z;
                }
            } else {
                const float lenSq = nx * nx + ny * ny + nz * nz;
                if (lenSq > 0.000001f) {
                    const float invLen = 1.0f / std::sqrt(lenSq);
                    nx *= invLen;
                    ny *= invLen;
                    nz *= invLen;
                }
            }

            pDst[3] = nx;
            pDst[4] = ny;
            pDst[5] = nz;
        }

        pDst[6] = pUV[i].x;
        pDst[7] = pUV[i].y;

        pDst += 8;
    }

    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(animatedVertices.size() * sizeof(float)), animatedVertices.data(), GL_STREAM_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void StudioSubmeshGPU::updateSkin(const std::vector<Matrix3x4>& boneTransforms,
                                  const std::vector<Matrix3x4>& worldTransforms,
                                  const glm::mat4& orientMat) {
    (void)orientMat;
    if (hasWeights) {
        updateSkinWeighted(worldTransforms);
    } else {
        updateSkinUnweighted(boneTransforms);
    }
}

void StudioModelData::release() {
    for (auto& sm : submeshes) {
        sm.release();
    }
    submeshes.clear();
    bodyparts.clear();

    for (GLuint tex : loadedTextures) {
        if (tex != 0) glDeleteTextures(1, &tex);
    }
    loadedTextures.clear();
    textureNames.clear();

    modelFileBuffer.clear();
    bones.clear();
    sequences.clear();
    poseToBone.clear();
    worldTransforms.clear();
    cachedBoneTransforms.clear();
    cachedWorldTransforms.clear();
    finalBoneTransforms.clear();
    finalWorldTransforms.clear();
    lastPosedSequence = -1;
    lastPosedFrame = -9999.0f;
    hasBoneInfo = false;
    hasBoneWeights = false;

    currentSequence = 0;
    currentFrame = 0.0f;
    isPlaying = true;
    isLooping = true;
    playbackSpeed = 1.0f;

    loaded = false;
    totalVertices = 0;
    totalTriangles = 0;
    maxDimension = 1.0f;
    center = glm::vec3(0.0f);
    boundsMin = glm::vec3(0.0f);
    boundsMax = glm::vec3(0.0f);
}

void StudioModelData::setSequence(int seqIndex) {
    if (seqIndex < 0 || seqIndex >= static_cast<int>(sequences.size())) return;
    currentSequence = seqIndex;
    currentFrame = 0.0f;
    applyPose(currentSequence, 0.0f, true);
}

void StudioModelData::updateAnimation(float deltaTime) {
    if (!loaded || sequences.empty() || !isPlaying) return;
    if (currentSequence < 0 || currentSequence >= static_cast<int>(sequences.size())) {
        currentSequence = 0;
    }

    const StudioSequenceInfo& seq = sequences[currentSequence];
    const float fps = (seq.fps > 0.001f) ? seq.fps : 30.0f;
    const int numFrames = std::max(1, seq.numFrames);

    if (numFrames <= 1) return;

    const float frameAdvance = fps * playbackSpeed * deltaTime;
    currentFrame += frameAdvance;

    if (isLooping || (seq.flags & 1)) { // 1 = STUDIO_LOOPING
        currentFrame = std::fmod(currentFrame, static_cast<float>(numFrames));
        if (currentFrame < 0.0f) currentFrame += static_cast<float>(numFrames);
    } else {
        if (currentFrame >= static_cast<float>(numFrames - 1)) {
            currentFrame = static_cast<float>(numFrames - 1);
            isPlaying = false;
        }
    }

    applyPose(currentSequence, currentFrame);
}

void StudioModelData::evaluateBones(int seqIdx, float frameTime,
                                   std::vector<Matrix3x4>& outBoneTransforms,
                                   std::vector<Matrix3x4>& outWorldTransforms) const {
    outBoneTransforms.resize(numBones);
    outWorldTransforms.resize(numBones);
    if (numBones <= 0) return;

    if (seqIdx < 0 || seqIdx >= static_cast<int>(sequences.size())) {
        seqIdx = 0;
    }

    const StudioSequenceInfo* pseq = sequences.empty() ? nullptr : &sequences[seqIdx];
    int numFrames = pseq ? pseq->numFrames : 1;
    if (numFrames < 1) numFrames = 1;

    float normFrame = frameTime;
    if (pseq && (pseq->flags & 1)) {
        if (numFrames > 1) {
            normFrame = std::fmod(normFrame, static_cast<float>(numFrames));
            if (normFrame < 0.0f) normFrame += static_cast<float>(numFrames);
        } else {
            normFrame = 0.0f;
        }
    } else {
        normFrame = std::clamp(normFrame, 0.0f, static_cast<float>(std::max(0, numFrames - 1)));
    }

    const int iFrame = static_cast<int>(std::floor(normFrame));
    const float s = normFrame - static_cast<float>(iFrame);

    const uint8_t* pAnimBase = nullptr;
    std::size_t animBaseSize = 0;
    if (pseq && pseq->animIndex > 0 && static_cast<std::size_t>(pseq->animIndex) < modelFileBuffer.size()) {
        pAnimBase = modelFileBuffer.data() + pseq->animIndex;
        animBaseSize = modelFileBuffer.size() - static_cast<std::size_t>(pseq->animIndex);
    }

    for (int b = 0; b < numBones; ++b) {
        const StudioBoneInfo& bone = bones[b];
        float pos[3];
        float q[4];

        if (pAnimBase && animBaseSize >= (static_cast<std::size_t>(numBones) * 12)) {
            const uint8_t* pBoneAnim = pAnimBase + b * 12;
            const std::size_t boneAnimRem = animBaseSize - b * 12;
            StudioCalcBonePosition(iFrame, s, bone, pBoneAnim, boneAnimRem, pos);
            StudioCalcBoneQuaternion(iFrame, s, bone, pBoneAnim, boneAnimRem, q);
        } else {
            pos[0] = bone.value[0];
            pos[1] = bone.value[1];
            pos[2] = bone.value[2];
            AngleQuaternion(&bone.value[3], q);
        }

        Matrix3x4 bonematrix(pos, q);

        if (bone.parent < 0 || bone.parent >= numBones) {
            outBoneTransforms[b] = bonematrix;
        } else {
            outBoneTransforms[b] = outBoneTransforms[bone.parent].ConcatTransforms(bonematrix);
        }
    }

    if (hasBoneInfo && hasBoneWeights && !poseToBone.empty()) {
        for (int b = 0; b < numBones; ++b) {
            if (b < static_cast<int>(poseToBone.size())) {
                outWorldTransforms[b] = outBoneTransforms[b].ConcatTransforms(poseToBone[b]);
            } else {
                outWorldTransforms[b] = outBoneTransforms[b];
            }
        }
    } else {
        outWorldTransforms = outBoneTransforms;
    }
}

void StudioModelData::applyPose(int seqIndex, float frameTime, bool force) {
    if (!loaded || submeshes.empty()) return;

    if (!force && seqIndex == lastPosedSequence && std::abs(frameTime - lastPosedFrame) < 0.0001f) {
        return;
    }
    lastPosedSequence = seqIndex;
    lastPosedFrame = frameTime;

    evaluateBones(seqIndex, frameTime, cachedBoneTransforms, cachedWorldTransforms);

    if (finalBoneTransforms.size() != static_cast<std::size_t>(numBones)) {
        finalBoneTransforms.resize(numBones);
    }
    if (finalWorldTransforms.size() != static_cast<std::size_t>(numBones)) {
        finalWorldTransforms.resize(numBones);
    }

    for (int b = 0; b < numBones; ++b) {
        finalBoneTransforms[b] = orient3x4.ConcatTransforms(cachedBoneTransforms[b]);
        finalWorldTransforms[b] = orient3x4.ConcatTransforms(cachedWorldTransforms[b]);
    }

    for (auto& sm : submeshes) {
        if (!sm.active) continue;
        if (sm.hasWeights) {
            sm.updateSkinWeighted(finalWorldTransforms);
        } else {
            sm.updateSkinUnweighted(finalBoneTransforms);
        }
    }
}

void StudioModelData::setBodygroup(int bodypartIndex, int submodelIndex) {
    if (bodypartIndex < 0 || bodypartIndex >= static_cast<int>(bodyparts.size())) return;
    auto& bp = bodyparts[bodypartIndex];
    if (submodelIndex < 0 || submodelIndex >= static_cast<int>(bp.submodels.size())) return;
    if (bp.currentSubmodel == submodelIndex) return;

    bp.currentSubmodel = submodelIndex;

    for (auto& sm : submeshes) {
        if (sm.bodypartIndex == bodypartIndex) {
            sm.active = (sm.submodelIndex == submodelIndex);
        }
    }

    recalculateActiveStats();
    applyPose(currentSequence, currentFrame, true);
}

int StudioModelData::getBodygroup(int bodypartIndex) const {
    if (bodypartIndex < 0 || bodypartIndex >= static_cast<int>(bodyparts.size())) return 0;
    return bodyparts[bodypartIndex].currentSubmodel;
}

void StudioModelData::setBody(int body) {
    for (int i = 0; i < static_cast<int>(bodyparts.size()); ++i) {
        auto& bp = bodyparts[i];
        if (bp.base > 0 && !bp.submodels.empty()) {
            int idx = (body / bp.base) % static_cast<int>(bp.submodels.size());
            setBodygroup(i, idx);
        }
    }
}

void StudioModelData::recalculateActiveStats() {
    totalVertices = 0;
    totalTriangles = 0;
    for (const auto& sm : submeshes) {
        if (sm.active) {
            totalVertices += static_cast<int>(sm.basePositions.size());
            totalTriangles += sm.numTris;
        }
    }
}

bool LoadStudioModel(const std::string& filepath, StudioModelData& outModel) {
    outModel.release();

    std::vector<uint8_t> buffer;
    if (!ReadBinaryFile(filepath, buffer)) {
        std::cerr << "[MDL] Failed to open file: " << filepath << std::endl;
        return false;
    }

    if (buffer.size() < sizeof(StudioHeader)) {
        std::cerr << "[MDL] File is too small to be a studio model: " << filepath << std::endl;
        return false;
    }

    const StudioHeader* pheader = reinterpret_cast<const StudioHeader*>(buffer.data());
    if (pheader->id != STUDIO_ID) {
        std::cerr << "[MDL] Invalid ID header (expected IDST): " << filepath << std::endl;
        return false;
    }
    if (pheader->version != STUDIO_VERSION) {
        std::cerr << "[MDL] Unsupported studio model version: " << pheader->version << " (expected 10)" << std::endl;
        return false;
    }

    outModel.filePath = filepath;
    outModel.name = std::string(pheader->name, strnlen(pheader->name, sizeof(pheader->name)));
    outModel.numBones = pheader->numbones;
    outModel.numBodyparts = pheader->numbodyparts;
    outModel.numSkins = pheader->numskinfamilies;

    // External texture model support (T.mdl / _t.mdl)
    std::vector<uint8_t> texBuffer;
    const StudioHeader* ptexhdr = pheader;
    const uint8_t* texBase = buffer.data();
    std::size_t texBufferSize = buffer.size();

    if (pheader->numtextures == 0) {
        fs::path modelPath(filepath);
        const std::string stem = modelPath.stem().string();
        const fs::path dir = modelPath.parent_path();

        const std::vector<std::string> candidates = {
            stem + "T.mdl",
            stem + "t.mdl",
            stem + "_T.mdl",
            stem + "_t.mdl"
        };

        bool foundTex = false;
        for (const auto& cand : candidates) {
            fs::path candPath = dir / cand;
            if (fs::exists(candPath) && ReadBinaryFile(candPath.string(), texBuffer)) {
                if (texBuffer.size() >= sizeof(StudioHeader)) {
                    const StudioHeader* checkHdr = reinterpret_cast<const StudioHeader*>(texBuffer.data());
                    if (checkHdr->id == STUDIO_ID && checkHdr->version == STUDIO_VERSION && checkHdr->numtextures > 0) {
                        ptexhdr = checkHdr;
                        texBase = texBuffer.data();
                        texBufferSize = texBuffer.size();
                        foundTex = true;
                        std::cout << "[MDL] Loaded external textures from " << cand << std::endl;
                        break;
                    }
                }
            }
        }

        if (!foundTex) {
            std::cerr << "[MDL] Model has 0 textures and external T.mdl was not found: " << filepath << std::endl;
        }
    }

    // Decode textures
    outModel.numTextures = ptexhdr->numtextures;
    if (outModel.numTextures > 0 && ptexhdr->textureindex > 0) {
        const std::size_t texOffset = static_cast<std::size_t>(ptexhdr->textureindex);
        outModel.textureNames.resize(outModel.numTextures);
        outModel.loadedTextures.resize(outModel.numTextures, 0);

        for (int t = 0; t < outModel.numTextures; ++t) {
            const std::size_t curOffset = texOffset + t * sizeof(StudioTexture);
            if (curOffset + sizeof(StudioTexture) > texBufferSize) break;

            const StudioTexture* ptex = reinterpret_cast<const StudioTexture*>(texBase + curOffset);
            outModel.textureNames[t] = std::string(ptex->name, strnlen(ptex->name, sizeof(ptex->name)));

            const int w = ptex->width;
            const int h = ptex->height;
            const std::size_t dataOffset = static_cast<std::size_t>(ptex->index);
            const std::size_t pixelCount = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);

            if (w > 0 && h > 0 && dataOffset + pixelCount + 768 <= texBufferSize) {
                const uint8_t* pPixels = texBase + dataOffset;
                const uint8_t* pPalette = pPixels + pixelCount;

                std::vector<uint8_t> rgba(pixelCount * 4);
                const bool isMasked = (ptex->name[0] == '{');

                for (std::size_t p = 0; p < pixelCount; ++p) {
                    const uint8_t idx = pPixels[p];
                    rgba[p * 4 + 0] = pPalette[idx * 3 + 0];
                    rgba[p * 4 + 1] = pPalette[idx * 3 + 1];
                    rgba[p * 4 + 2] = pPalette[idx * 3 + 2];
                    rgba[p * 4 + 3] = (isMasked && idx == 255) ? 0 : 255;
                }

                GLuint glTexture = 0;
                glGenTextures(1, &glTexture);
                glBindTexture(GL_TEXTURE_2D, glTexture);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
                glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
                glGenerateMipmap(GL_TEXTURE_2D);
                glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
                glBindTexture(GL_TEXTURE_2D, 0);

                outModel.loadedTextures[t] = glTexture;
            }
        }
    }

    // Parse Bones
    if (pheader->numbones > 0 && pheader->boneindex > 0) {
        const std::size_t boneOffset = static_cast<std::size_t>(pheader->boneindex);
        outModel.bones.resize(pheader->numbones);

        for (int b = 0; b < pheader->numbones; ++b) {
            const std::size_t curOffset = boneOffset + b * sizeof(StudioBone);
            if (curOffset + sizeof(StudioBone) > buffer.size()) break;

            const StudioBone* pbone = reinterpret_cast<const StudioBone*>(buffer.data() + curOffset);
            outModel.bones[b].name = std::string(pbone->name, strnlen(pbone->name, sizeof(pbone->name)));
            outModel.bones[b].parent = pbone->parent;
            outModel.bones[b].flags = pbone->flags;
            for (int i = 0; i < 6; ++i) {
                outModel.bones[b].boneController[i] = pbone->bonecontroller[i];
                outModel.bones[b].value[i] = pbone->value[i];
                outModel.bones[b].scale[i] = pbone->scale[i];
            }
        }
    }

    outModel.hasBoneInfo = (pheader->flags & STUDIO_HAS_BONEINFO) != 0;
    outModel.hasBoneWeights = (pheader->flags & STUDIO_HAS_BONEWEIGHTS) != 0;
    outModel.poseToBone.assign(pheader->numbones, Matrix3x4());
    if (outModel.hasBoneInfo && pheader->boneindex > 0 && pheader->numbones > 0) {
        const std::size_t boneInfoOffset = static_cast<std::size_t>(pheader->boneindex) +
                                           static_cast<std::size_t>(pheader->numbones) * sizeof(StudioBone);
        for (int b = 0; b < pheader->numbones; ++b) {
            const std::size_t curOffset = boneInfoOffset + b * sizeof(StudioBoneInfoBlock);
            if (curOffset + sizeof(StudioBoneInfoBlock) <= buffer.size()) {
                const auto* pInfo = reinterpret_cast<const StudioBoneInfoBlock*>(buffer.data() + curOffset);
                Matrix3x4 local;
                local.mat[0][0] = pInfo->poseToBone[0][0];
                local.mat[0][1] = pInfo->poseToBone[1][0];
                local.mat[0][2] = pInfo->poseToBone[2][0];

                local.mat[1][0] = pInfo->poseToBone[0][1];
                local.mat[1][1] = pInfo->poseToBone[1][1];
                local.mat[1][2] = pInfo->poseToBone[2][1];

                local.mat[2][0] = pInfo->poseToBone[0][2];
                local.mat[2][1] = pInfo->poseToBone[1][2];
                local.mat[2][2] = pInfo->poseToBone[2][2];

                local.mat[3][0] = pInfo->poseToBone[0][3];
                local.mat[3][1] = pInfo->poseToBone[1][3];
                local.mat[3][2] = pInfo->poseToBone[2][3];

                outModel.poseToBone[b] = local;
            }
        }
    }

    // Parse Sequences
    if (pheader->numseq > 0 && pheader->seqindex > 0) {
        const std::size_t seqOffset = static_cast<std::size_t>(pheader->seqindex);
        outModel.sequences.resize(pheader->numseq);

        for (int s = 0; s < pheader->numseq; ++s) {
            const std::size_t curOffset = seqOffset + s * sizeof(StudioSequence);
            if (curOffset + sizeof(StudioSequence) > buffer.size()) break;

            const StudioSequence* pseq = reinterpret_cast<const StudioSequence*>(buffer.data() + curOffset);
            std::string sLabel(pseq->label, strnlen(pseq->label, sizeof(pseq->label)));
            if (sLabel.empty()) sLabel = "seq_" + std::to_string(s);

            outModel.sequences[s].name = sLabel;
            outModel.sequences[s].fps = (pseq->fps > 0.001f) ? pseq->fps : 30.0f;
            outModel.sequences[s].flags = pseq->flags;
            outModel.sequences[s].numFrames = std::max(1, static_cast<int>(pseq->numframes));
            outModel.sequences[s].animIndex = pseq->animindex;
            outModel.sequences[s].seqGroup = pseq->seqgroup;
            outModel.sequences[s].bbMin = glm::vec3(pseq->bbmin[0], pseq->bbmin[1], pseq->bbmin[2]);
            outModel.sequences[s].bbMax = glm::vec3(pseq->bbmax[0], pseq->bbmax[1], pseq->bbmax[2]);
        }
    }

    // Store raw file buffer for continuous animation decoding
    outModel.modelFileBuffer = buffer;

    // Coordinate system conversion matrix: GoldSrc (X forward, Y left, Z up) -> OpenGL (X right, Y up, Z towards viewer)
    glm::mat4 orientMat(1.0f);
    orientMat = glm::rotate(orientMat, glm::radians(-90.0f), glm::vec3(1.0f, 0.0f, 0.0f));
    orientMat = glm::rotate(orientMat, glm::radians(-90.0f), glm::vec3(0.0f, 0.0f, 1.0f));
    outModel.orientMat = orientMat;
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 3; ++r) {
            outModel.orient3x4.mat[c][r] = orientMat[c][r];
        }
    }

    // Skin table
    const int16_t* pskinref = nullptr;
    if (ptexhdr->skinindex > 0 && ptexhdr->skinindex + ptexhdr->numskinref * sizeof(int16_t) <= texBufferSize) {
        pskinref = reinterpret_cast<const int16_t*>(texBase + ptexhdr->skinindex);
    }

    // Parse Bodyparts, Models and Meshes
    if (pheader->numbodyparts > 0 && pheader->bodypartindex > 0) {
        const std::size_t bpOffset = static_cast<std::size_t>(pheader->bodypartindex);

        for (int bp = 0; bp < pheader->numbodyparts; ++bp) {
            const std::size_t curBpOffset = bpOffset + bp * sizeof(StudioBodypart);
            if (curBpOffset + sizeof(StudioBodypart) > buffer.size()) break;

            const StudioBodypart* pbp = reinterpret_cast<const StudioBodypart*>(buffer.data() + curBpOffset);
            const std::string bpName(pbp->name, strnlen(pbp->name, sizeof(pbp->name)));

            if (pbp->nummodels <= 0 || pbp->modelindex <= 0) continue;

            StudioBodypartInfo bpInfo;
            bpInfo.name = bpName;
            bpInfo.base = pbp->base;
            bpInfo.numModels = pbp->nummodels;
            bpInfo.currentSubmodel = 0;

            const std::size_t modelsBaseOffset = static_cast<std::size_t>(pbp->modelindex);

            for (int mdlIdx = 0; mdlIdx < pbp->nummodels; ++mdlIdx) {
                const std::size_t curModelOffset = modelsBaseOffset + mdlIdx * sizeof(StudioModelHeader);
                if (curModelOffset + sizeof(StudioModelHeader) > buffer.size()) break;

                const StudioModelHeader* pmodel = reinterpret_cast<const StudioModelHeader*>(buffer.data() + curModelOffset);
                const std::string modelName(pmodel->name, strnlen(pmodel->name, sizeof(pmodel->name)));

                StudioSubmodelInfo submodelInfo;
                submodelInfo.name = modelName.empty() ? ("model_" + std::to_string(mdlIdx)) : modelName;
                submodelInfo.numVerts = pmodel->numverts;

                // Vertices and bone info
                const int numverts = pmodel->numverts;
                const uint8_t* pvertinfo = (pmodel->vertinfoindex > 0 && static_cast<std::size_t>(pmodel->vertinfoindex) + static_cast<std::size_t>(numverts) <= buffer.size())
                    ? (buffer.data() + pmodel->vertinfoindex) : nullptr;
                const float* pverts = (pmodel->vertindex > 0 && static_cast<std::size_t>(pmodel->vertindex) + static_cast<std::size_t>(numverts) * 3 * sizeof(float) <= buffer.size())
                    ? reinterpret_cast<const float*>(buffer.data() + pmodel->vertindex) : nullptr;

                // Normals and normal bone info
                const int numnorms = pmodel->numnorms;
                const uint8_t* pnorminfo = (pmodel->norminfoindex > 0 && static_cast<std::size_t>(pmodel->norminfoindex) + static_cast<std::size_t>(numnorms) <= buffer.size())
                    ? (buffer.data() + pmodel->norminfoindex) : nullptr;
                const float* pnorms = (pmodel->normindex > 0 && static_cast<std::size_t>(pmodel->normindex) + static_cast<std::size_t>(numnorms) * 3 * sizeof(float) <= buffer.size())
                    ? reinterpret_cast<const float*>(buffer.data() + pmodel->normindex) : nullptr;

                // Optional bone weights
                const bool modelHasWeights = outModel.hasBoneWeights && (pmodel->blendvertinfoindex > 0);
                const StudioBoneWeight* pvertweights = (modelHasWeights && static_cast<std::size_t>(pmodel->blendvertinfoindex) + static_cast<std::size_t>(numverts) * sizeof(StudioBoneWeight) <= buffer.size())
                    ? reinterpret_cast<const StudioBoneWeight*>(buffer.data() + pmodel->blendvertinfoindex) : nullptr;
                const StudioBoneWeight* pnormweights = (modelHasWeights && pmodel->blendnorminfoindex > 0 && static_cast<std::size_t>(pmodel->blendnorminfoindex) + static_cast<std::size_t>(numnorms) * sizeof(StudioBoneWeight) <= buffer.size())
                    ? reinterpret_cast<const StudioBoneWeight*>(buffer.data() + pmodel->blendnorminfoindex) : nullptr;

                if (pverts && numverts > 0 && pmodel->nummesh > 0 && pmodel->meshindex > 0) {
                    const std::size_t meshOffset = static_cast<std::size_t>(pmodel->meshindex);

                    for (int m = 0; m < pmodel->nummesh; ++m) {
                        const std::size_t curMeshOffset = meshOffset + m * sizeof(StudioMeshHeader);
                        if (curMeshOffset + sizeof(StudioMeshHeader) > buffer.size()) break;

                        const StudioMeshHeader* pmesh = reinterpret_cast<const StudioMeshHeader*>(buffer.data() + curMeshOffset);

                        int actualTexIdx = pmesh->skinref;
                        if (pskinref && pmesh->skinref >= 0 && pmesh->skinref < ptexhdr->numskinref) {
                            actualTexIdx = pskinref[pmesh->skinref];
                        }
                        actualTexIdx = std::clamp(actualTexIdx, 0, std::max(0, outModel.numTextures - 1));

                        int texW = 256;
                        int texH = 256;
                        int32_t texFlags = 0;
                        std::string texName = "default";
                        GLuint defTex = 0;

                        if (!outModel.textureNames.empty() && actualTexIdx < static_cast<int>(outModel.textureNames.size())) {
                            texName = outModel.textureNames[actualTexIdx];
                            defTex = outModel.loadedTextures[actualTexIdx];
                        }

                        if (ptexhdr->textureindex > 0) {
                            const std::size_t tOff = static_cast<std::size_t>(ptexhdr->textureindex) + actualTexIdx * sizeof(StudioTexture);
                            if (tOff + sizeof(StudioTexture) <= texBufferSize) {
                                const StudioTexture* pt = reinterpret_cast<const StudioTexture*>(texBase + tOff);
                                if (pt->width > 0) texW = pt->width;
                                if (pt->height > 0) texH = pt->height;
                                texFlags = pt->flags;
                            }
                        }

                        // 0x80000000 in texture flags indicates float16 texture coordinates ($freecoords in Prime studiomdl)
                        bool isFloat16 = (static_cast<uint32_t>(texFlags) & 0x80000000u) != 0;

                        // Fallback heuristic: check if first command coords look like half-floats
                        if (!isFloat16 && pmesh->triindex > 0 && pmesh->triindex + 10 < static_cast<int32_t>(buffer.size())) {
                            const int16_t* testPtr = reinterpret_cast<const int16_t*>(buffer.data() + pmesh->triindex);
                            const int16_t testCount = *testPtr++;
                            if (testCount != 0) {
                                const int16_t s0 = testPtr[2];
                                const int16_t t0 = testPtr[3];
                                if ((std::abs(s0) > 4096 || std::abs(t0) > 4096) && texW <= 2048 && texH <= 2048) {
                                    const float testU = HalfToFloat(static_cast<uint16_t>(s0));
                                    const float testV = HalfToFloat(static_cast<uint16_t>(t0));
                                    if (std::abs(testU) < 32.0f && std::abs(testV) < 32.0f &&
                                        !std::isnan(testU) && !std::isnan(testV) && !std::isinf(testU) && !std::isinf(testV)) {
                                        isFloat16 = true;
                                    }
                                }
                            }
                        }

                        const float sFactor = (texW > 0) ? (1.0f / static_cast<float>(texW)) : 1.0f;
                        const float tFactor = (texH > 0) ? (1.0f / static_cast<float>(texH)) : 1.0f;

                        // Unpack triangle strip / fan command list and build base vertex arrays
                        std::vector<glm::vec3> meshBasePositions;
                        std::vector<glm::vec3> meshBaseNormals;
                        std::vector<glm::vec2> meshUVs;
                        std::vector<uint8_t> meshVertBones;
                        std::vector<uint8_t> meshNormBones;
                        std::vector<StudioBoneWeight> meshVertWeights;
                        std::vector<StudioBoneWeight> meshNormWeights;
                        std::vector<unsigned int> meshIndices;

                        if (pmesh->triindex > 0 && pmesh->triindex < static_cast<int32_t>(buffer.size())) {
                            const int16_t* ptr = reinterpret_cast<const int16_t*>(buffer.data() + pmesh->triindex);
                            const int16_t* endPtr = reinterpret_cast<const int16_t*>(buffer.data() + buffer.size());

                            while (ptr < endPtr) {
                                const int16_t count = *ptr++;
                                if (count == 0) break;

                                const bool isStrip = (count > 0);
                                const int numStripVerts = isStrip ? count : -count;
                                if (numStripVerts <= 0 || ptr + numStripVerts * 4 > endPtr) break;

                                const unsigned int baseIndex = static_cast<unsigned int>(meshBasePositions.size());

                                for (int v = 0; v < numStripVerts; ++v) {
                                    const int16_t vIdx = *ptr++;
                                    const int16_t nIdx = *ptr++;
                                    const int16_t sCoord = *ptr++;
                                    const int16_t tCoord = *ptr++;

                                    glm::vec3 rawPos(0.0f);
                                    uint8_t bId = 0;
                                    if (vIdx >= 0 && vIdx < numverts) {
                                        rawPos = glm::vec3(pverts[vIdx * 3 + 0], pverts[vIdx * 3 + 1], pverts[vIdx * 3 + 2]);
                                        if (pvertinfo) bId = pvertinfo[vIdx];
                                    }

                                    glm::vec3 rawNorm(0.0f, 1.0f, 0.0f);
                                    uint8_t nbId = bId;
                                    if (nIdx >= 0 && nIdx < numnorms && pnorms) {
                                        rawNorm = glm::vec3(pnorms[nIdx * 3 + 0], pnorms[nIdx * 3 + 1], pnorms[nIdx * 3 + 2]);
                                        if (pnorminfo) nbId = pnorminfo[nIdx];
                                    }

                                    StudioBoneWeight vw;
                                    if (pvertweights && vIdx >= 0 && vIdx < numverts) {
                                        vw = pvertweights[vIdx];
                                    } else {
                                        vw.weight[0] = 255; vw.weight[1] = vw.weight[2] = vw.weight[3] = 0;
                                        vw.bone[0] = static_cast<int8_t>(bId); vw.bone[1] = vw.bone[2] = vw.bone[3] = -1;
                                    }

                                    StudioBoneWeight nw;
                                    if (pnormweights && nIdx >= 0 && nIdx < numnorms) {
                                        nw = pnormweights[nIdx];
                                    } else if (pvertweights && vIdx >= 0 && vIdx < numverts) {
                                        nw = pvertweights[vIdx];
                                    } else {
                                        nw.weight[0] = 255; nw.weight[1] = nw.weight[2] = nw.weight[3] = 0;
                                        nw.bone[0] = static_cast<int8_t>(nbId); nw.bone[1] = nw.bone[2] = nw.bone[3] = -1;
                                    }

                                    float u = 0.0f;
                                    float vCoord = 0.0f;
                                    if (isFloat16) {
                                        u = HalfToFloat(static_cast<uint16_t>(sCoord));
                                        vCoord = HalfToFloat(static_cast<uint16_t>(tCoord));
                                    } else {
                                        u = static_cast<float>(sCoord) * sFactor;
                                        vCoord = static_cast<float>(tCoord) * tFactor;
                                    }

                                    meshBasePositions.push_back(rawPos);
                                    meshBaseNormals.push_back(rawNorm);
                                    meshUVs.push_back(glm::vec2(u, vCoord));
                                    meshVertBones.push_back(bId);
                                    meshNormBones.push_back(nbId);
                                    meshVertWeights.push_back(vw);
                                    meshNormWeights.push_back(nw);
                                }

                                if (isStrip) {
                                    for (int i = 0; i < numStripVerts - 2; ++i) {
                                        if (i % 2 == 0) {
                                            meshIndices.push_back(baseIndex + i);
                                            meshIndices.push_back(baseIndex + i + 1);
                                            meshIndices.push_back(baseIndex + i + 2);
                                        } else {
                                            meshIndices.push_back(baseIndex + i + 1);
                                            meshIndices.push_back(baseIndex + i);
                                            meshIndices.push_back(baseIndex + i + 2);
                                        }
                                    }
                                } else {
                                    for (int i = 1; i < numStripVerts - 1; ++i) {
                                        meshIndices.push_back(baseIndex);
                                        meshIndices.push_back(baseIndex + i);
                                        meshIndices.push_back(baseIndex + i + 1);
                                    }
                                }
                            }
                        }

                        if (!meshIndices.empty()) {
                            StudioSubmeshGPU submesh;
                            submesh.skinref = pmesh->skinref;
                            submesh.textureIndex = actualTexIdx;
                            submesh.textureName = texName;
                            submesh.defaultTexture = defTex;
                            submesh.textureWidth = texW;
                            submesh.textureHeight = texH;
                            submesh.modelName = submodelInfo.name;
                            submesh.bodypartName = bpName;
                            submesh.bodypartIndex = bp;
                            submesh.submodelIndex = mdlIdx;
                            submesh.active = (mdlIdx == 0);
                            submesh.numTris = static_cast<int>(meshIndices.size() / 3);
                            submesh.indexCount = static_cast<GLsizei>(meshIndices.size());

                            submodelInfo.numTris += submesh.numTris;
                            const int globalIdx = static_cast<int>(outModel.submeshes.size());
                            submodelInfo.submeshIndices.push_back(globalIdx);

                            submesh.basePositions = std::move(meshBasePositions);
                            submesh.baseNormals = std::move(meshBaseNormals);
                            submesh.uvs = std::move(meshUVs);
                            submesh.vertBones = std::move(meshVertBones);
                            submesh.normBones = std::move(meshNormBones);
                            submesh.vertWeights = std::move(meshVertWeights);
                            submesh.normWeights = std::move(meshNormWeights);
                            submesh.hasWeights = (pvertweights != nullptr);
                            submesh.animatedVertices.resize(submesh.basePositions.size() * 8, 0.0f);

                            glGenVertexArrays(1, &submesh.vao);
                            glGenBuffers(1, &submesh.vbo);
                            glGenBuffers(1, &submesh.ebo);

                            glBindVertexArray(submesh.vao);
                            glBindBuffer(GL_ARRAY_BUFFER, submesh.vbo);
                            glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(submesh.animatedVertices.size() * sizeof(float)), nullptr, GL_STREAM_DRAW);

                            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, submesh.ebo);
                            glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(meshIndices.size() * sizeof(unsigned int)), meshIndices.data(), GL_STATIC_DRAW);

                            // Layout: pos(0: 3f), normal(1: 3f), texCoord(2: 2f)
                            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), reinterpret_cast<void*>(0));
                            glEnableVertexAttribArray(0);

                            glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), reinterpret_cast<void*>(3 * sizeof(float)));
                            glEnableVertexAttribArray(1);

                            glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), reinterpret_cast<void*>(6 * sizeof(float)));
                            glEnableVertexAttribArray(2);

                            glBindVertexArray(0);

                            outModel.submeshes.push_back(std::move(submesh));
                        }
                    }
                }

                bpInfo.submodels.push_back(std::move(submodelInfo));
            }

            outModel.bodyparts.push_back(std::move(bpInfo));
        }
    }

    outModel.loaded = !outModel.submeshes.empty();

    if (outModel.loaded) {
        // Initial pose for ALL submeshes once so all GPU VBO buffers are populated with resting geometry
        outModel.currentSequence = 0;
        outModel.currentFrame = 0.0f;
        outModel.isPlaying = true;
        outModel.isLooping = true;
        outModel.playbackSpeed = 1.0f;

        outModel.evaluateBones(0, 0.0f, outModel.cachedBoneTransforms, outModel.cachedWorldTransforms);
        outModel.finalBoneTransforms.resize(outModel.numBones);
        outModel.finalWorldTransforms.resize(outModel.numBones);
        for (int b = 0; b < outModel.numBones; ++b) {
            outModel.finalBoneTransforms[b] = outModel.orient3x4.ConcatTransforms(outModel.cachedBoneTransforms[b]);
            outModel.finalWorldTransforms[b] = outModel.orient3x4.ConcatTransforms(outModel.cachedWorldTransforms[b]);
        }
        for (auto& sm : outModel.submeshes) {
            if (sm.hasWeights) {
                sm.updateSkinWeighted(outModel.finalWorldTransforms);
            } else {
                sm.updateSkinUnweighted(outModel.finalBoneTransforms);
            }
        }
        outModel.lastPosedSequence = 0;
        outModel.lastPosedFrame = 0.0f;

        outModel.recalculateActiveStats();

        // Compute model bounding box from active posed vertices
        glm::vec3 globalMin(1e9f);
        glm::vec3 globalMax(-1e9f);
        bool hasVerts = false;

        for (const auto& sm : outModel.submeshes) {
            if (!sm.active) continue;
            const std::size_t vCount = sm.basePositions.size();
            for (std::size_t i = 0; i < vCount; ++i) {
                const glm::vec3 p(sm.animatedVertices[i * 8 + 0], sm.animatedVertices[i * 8 + 1], sm.animatedVertices[i * 8 + 2]);
                globalMin = glm::min(globalMin, p);
                globalMax = glm::max(globalMax, p);
                hasVerts = true;
            }
        }

        if (hasVerts) {
            outModel.boundsMin = globalMin;
            outModel.boundsMax = globalMax;
            outModel.center = (globalMin + globalMax) * 0.5f;
            const glm::vec3 dim = globalMax - globalMin;
            outModel.maxDimension = std::max({dim.x, dim.y, dim.z, 0.01f});
        }

        std::cout << "[MDL] Model loaded successfully: " << outModel.name << " ("
                  << outModel.bodyparts.size() << " bodyparts, "
                  << outModel.submeshes.size() << " submeshes, "
                  << outModel.totalTriangles << " active triangles, "
                  << outModel.sequences.size() << " sequences, bounds maxDim="
                  << outModel.maxDimension << ")" << std::endl;
    }

    return outModel.loaded;
}

std::string OpenFileDialogMDL() {
#ifdef _WIN32
    char filename[MAX_PATH] = "";
    OPENFILENAMEA ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = nullptr;
    ofn.lpstrFilter = "Half-Life / GoldSrc Models (*.mdl)\0*.mdl\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = filename;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
    ofn.lpstrDefExt = "mdl";
    if (GetOpenFileNameA(&ofn)) {
        return std::string(filename);
    }
#endif
    return "";
}
