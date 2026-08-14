    struct TransformState
    {
        std::array<float, 3> position{ 0.0f, 0.0f, 0.0f };
        std::array<float, 3> rotation{ 0.0f, 0.0f, 0.0f };
        std::array<float, 3> scale{ 1.0f, 1.0f, 1.0f };
    };

    Mat4f ComposeRotationMatrix(const std::array<float, 3>& rotation)
    {
        return Multiply(Multiply(RotationZ(rotation[2]), RotationY(rotation[1])), RotationX(rotation[0]));
    }

    Mat4f ComposeTransform(const TransformState& transform)
    {
        const Vec3f position{ transform.position[0], transform.position[1], transform.position[2] };
        const Vec3f scale{ transform.scale[0], transform.scale[1], transform.scale[2] };
        const Mat4f scaleMatrix = Scale(scale);
        const Mat4f rotationMatrix = ComposeRotationMatrix(transform.rotation);
        return Multiply(Translation(position), Multiply(rotationMatrix, scaleMatrix));
    }

    Mat4f ComposeNormalTransform(const TransformState& transform)
    {
        const Vec3f inverseScale
        {
            std::fabs(transform.scale[0]) > 0.00001f ? 1.0f / transform.scale[0] : 0.0f,
            std::fabs(transform.scale[1]) > 0.00001f ? 1.0f / transform.scale[1] : 0.0f,
            std::fabs(transform.scale[2]) > 0.00001f ? 1.0f / transform.scale[2] : 0.0f
        };

        return Multiply(ComposeRotationMatrix(transform.rotation), Scale(inverseScale));
    }

    void ToColumnMajorMatrix(const Mat4f& matrix, float out[16])
    {
        for (int row = 0; row < 4; ++row)
        {
            for (int col = 0; col < 4; ++col)
            {
                out[col * 4 + row] = matrix.m[row][col];
            }
        }
    }

    Mat4f FromColumnMajorMatrix(const float values[16])
    {
        Mat4f matrix{};
        for (int row = 0; row < 4; ++row)
        {
            for (int col = 0; col < 4; ++col)
            {
                matrix.m[row][col] = values[col * 4 + row];
            }
        }
        return matrix;
    }

    Mat4f InverseMatrix(const Mat4f& matrix)
    {
        DirectX::XMFLOAT4X4 directXMatrix{};
        for (int row = 0; row < 4; ++row)
        {
            for (int col = 0; col < 4; ++col)
            {
                directXMatrix.m[row][col] = matrix.m[row][col];
            }
        }

        const DirectX::XMMATRIX loaded = DirectX::XMLoadFloat4x4(&directXMatrix);
        DirectX::XMVECTOR determinant{};
        const DirectX::XMMATRIX inverse = DirectX::XMMatrixInverse(&determinant, loaded);
        DirectX::XMStoreFloat4x4(&directXMatrix, inverse);

        Mat4f result{};
        for (int row = 0; row < 4; ++row)
        {
            for (int col = 0; col < 4; ++col)
            {
                result.m[row][col] = directXMatrix.m[row][col];
            }
        }
        return result;
    }

    TransformState TransformFromColumnMajorMatrix(const float values[16])
    {
        float translation[3]{};
        float rotation[3]{};
        float scale[3]{};
        ImGuizmo::DecomposeMatrixToComponents(values, translation, rotation, scale);

        TransformState transform{};
        transform.position = { translation[0], translation[1], translation[2] };
        transform.rotation = { rotation[0], rotation[1], rotation[2] };
        transform.scale = { scale[0], scale[1], scale[2] };
        return transform;
    }

    float NormalizeDegrees(float degrees)
    {
        if (!std::isfinite(degrees))
        {
            return 0.0f;
        }
        degrees = std::fmod(degrees, 360.0f);
        if (degrees > 180.0f)
        {
            degrees -= 360.0f;
        }
        else if (degrees < -180.0f)
        {
            degrees += 360.0f;
        }
        return degrees;
    }

    Vec3f ExtractPoint3(const Vec4f& value)
    {
        return Vec3f{ value.x, value.y, value.z };
    }

    bool TryExtractHomogeneousPoint3(const Vec4f& value, Vec3f& outPoint)
    {
        if (std::fabs(value.w) <= 0.000001f)
        {
            return false;
        }

        const float inverseW = 1.0f / value.w;
        outPoint = Vec3f{ value.x * inverseW, value.y * inverseW, value.z * inverseW };
        return std::isfinite(outPoint.x) && std::isfinite(outPoint.y) && std::isfinite(outPoint.z);
    }

    std::array<float, 4> BrightenColor(const std::array<float, 4>& color, float factor)
    {
        return MakeColor(
            std::clamp(color[0] * factor, 0.0f, 1.0f),
            std::clamp(color[1] * factor, 0.0f, 1.0f),
            std::clamp(color[2] * factor, 0.0f, 1.0f),
            color[3]);
    }

    std::array<float, 4> MultiplyColors(const std::array<float, 4>& lhs, const std::array<float, 4>& rhs)
    {
        return
        {
            lhs[0] * rhs[0],
            lhs[1] * rhs[1],
            lhs[2] * rhs[2],
            lhs[3] * rhs[3]
        };
    }

    struct Bounds3f
    {
        Vec3f min
        {
            std::numeric_limits<float>::max(),
            std::numeric_limits<float>::max(),
            std::numeric_limits<float>::max()
        };
        Vec3f max
        {
            -std::numeric_limits<float>::max(),
            -std::numeric_limits<float>::max(),
            -std::numeric_limits<float>::max()
        };
        bool valid = false;
    };

    void ExpandBounds(Bounds3f& bounds, const Vec3f& point)
    {
        if (!bounds.valid)
        {
            bounds.min = point;
            bounds.max = point;
            bounds.valid = true;
            return;
        }

        bounds.min.x = std::min(bounds.min.x, point.x);
        bounds.min.y = std::min(bounds.min.y, point.y);
        bounds.min.z = std::min(bounds.min.z, point.z);
        bounds.max.x = std::max(bounds.max.x, point.x);
        bounds.max.y = std::max(bounds.max.y, point.y);
        bounds.max.z = std::max(bounds.max.z, point.z);
    }

    bool RayIntersectsBounds(const Vec3f& origin, const Vec3f& direction, const Bounds3f& bounds, float& outDistance)
    {
        if (!bounds.valid)
        {
            return false;
        }

        float tMin = 0.0f;
        float tMax = FLT_MAX;

        auto intersectAxis = [&](float axisOrigin, float axisDirection, float axisMin, float axisMax) -> bool
            {
                if (std::fabs(axisDirection) <= 0.000001f)
                {
                    return axisOrigin >= axisMin && axisOrigin <= axisMax;
                }

                float axisT0 = (axisMin - axisOrigin) / axisDirection;
                float axisT1 = (axisMax - axisOrigin) / axisDirection;
                if (axisT0 > axisT1)
                {
                    std::swap(axisT0, axisT1);
                }

                tMin = std::max(tMin, axisT0);
                tMax = std::min(tMax, axisT1);
                return tMin <= tMax;
            };

        if (!intersectAxis(origin.x, direction.x, bounds.min.x, bounds.max.x)
            || !intersectAxis(origin.y, direction.y, bounds.min.y, bounds.max.y)
            || !intersectAxis(origin.z, direction.z, bounds.min.z, bounds.max.z))
        {
            return false;
        }

        outDistance = tMin;
        return outDistance >= 0.0f;
    }

    bool RayIntersectsTriangle(
        const Vec3f& origin,
        const Vec3f& direction,
        const Vec3f& p0,
        const Vec3f& p1,
        const Vec3f& p2,
        float& outDistance)
    {
        constexpr float kEpsilon = 0.000001f;
        const Vec3f edge01 = p1 - p0;
        const Vec3f edge02 = p2 - p0;
        const Vec3f pvec = Cross(direction, edge02);
        const float determinant = Dot(edge01, pvec);
        if (std::fabs(determinant) <= kEpsilon)
        {
            return false;
        }

        const float inverseDeterminant = 1.0f / determinant;
        const Vec3f tvec = origin - p0;
        const float u = Dot(tvec, pvec) * inverseDeterminant;
        if (u < 0.0f || u > 1.0f)
        {
            return false;
        }

        const Vec3f qvec = Cross(tvec, edge01);
        const float v = Dot(direction, qvec) * inverseDeterminant;
        if (v < 0.0f || u + v > 1.0f)
        {
            return false;
        }

        const float distance = Dot(edge02, qvec) * inverseDeterminant;
        if (distance < 0.0f)
        {
            return false;
        }

        outDistance = distance;
        return true;
    }

    std::array<Vec3f, 8> BoundsCorners(const Bounds3f& bounds)
    {
        return
        {
            Vec3f{ bounds.min.x, bounds.min.y, bounds.min.z },
            Vec3f{ bounds.min.x, bounds.max.y, bounds.min.z },
            Vec3f{ bounds.max.x, bounds.max.y, bounds.min.z },
            Vec3f{ bounds.max.x, bounds.min.y, bounds.min.z },
            Vec3f{ bounds.min.x, bounds.min.y, bounds.max.z },
            Vec3f{ bounds.min.x, bounds.max.y, bounds.max.z },
            Vec3f{ bounds.max.x, bounds.max.y, bounds.max.z },
            Vec3f{ bounds.max.x, bounds.min.y, bounds.max.z }
        };
    }

    void AppendWireBounds(std::vector<SceneVertex>& output, const Bounds3f& bounds, const Mat4f& model, const Mat4f& /*viewProj*/, const std::array<float, 4>& color)
    {
        if (!bounds.valid)
        {
            return;
        }

        const std::array<Vec3f, 8> corners = BoundsCorners(bounds);
        std::array<Vec4f, 8> transformedCorners{};
        for (std::size_t cornerIndex = 0; cornerIndex < corners.size(); ++cornerIndex)
        {
            transformedCorners[cornerIndex] = TransformPoint(corners[cornerIndex], model);
        }

        for (const auto& edge : kCubeEdges)
        {
            AppendLine(
                output,
                transformedCorners[static_cast<std::size_t>(edge[0])],
                transformedCorners[static_cast<std::size_t>(edge[1])],
                color);
        }
    }

    const std::array<Vec3f, 5> kCameraGlyphLocalPoints
    {
        Vec3f{ 0.0f, 0.0f, 0.0f },
        Vec3f{ -0.65f, 0.45f, 1.1f },
        Vec3f{ 0.65f, 0.45f, 1.1f },
        Vec3f{ 0.65f, -0.45f, 1.1f },
        Vec3f{ -0.65f, -0.45f, 1.1f }
    };

    void AppendCameraGlyph(std::vector<SceneVertex>& output, const TransformState& transform, const Mat4f& /*viewProj*/, const std::array<float, 4>& color)
    {
        const Mat4f model = ComposeTransform(transform);
        std::array<Vec4f, 5> transformedPoints{};
        for (std::size_t i = 0; i < kCameraGlyphLocalPoints.size(); ++i)
        {
            transformedPoints[i] = TransformPoint(kCameraGlyphLocalPoints[i], model);
        }

        AppendLine(output, transformedPoints[0], transformedPoints[1], color);
        AppendLine(output, transformedPoints[0], transformedPoints[2], color);
        AppendLine(output, transformedPoints[0], transformedPoints[3], color);
        AppendLine(output, transformedPoints[0], transformedPoints[4], color);

        AppendLine(output, transformedPoints[1], transformedPoints[2], color);
        AppendLine(output, transformedPoints[2], transformedPoints[3], color);
        AppendLine(output, transformedPoints[3], transformedPoints[4], color);
        AppendLine(output, transformedPoints[4], transformedPoints[1], color);
    }

    void AppendDirectionalLightGlyph(std::vector<SceneVertex>& output, const TransformState& transform, const Mat4f& /*viewProj*/, const std::array<float, 4>& color)
    {
        const Mat4f model = ComposeTransform(transform);
        const std::array<Vec3f, 7> localPoints
        {
            Vec3f{ 0.0f, 0.0f, 0.0f },
            Vec3f{ 0.0f, 0.0f, 1.35f },
            Vec3f{ -0.24f, 0.18f, 0.88f },
            Vec3f{ 0.24f, 0.18f, 0.88f },
            Vec3f{ 0.24f, -0.18f, 0.88f },
            Vec3f{ -0.24f, -0.18f, 0.88f },
            Vec3f{ 0.0f, 0.0f, 1.8f }
        };

        std::array<Vec4f, 7> transformed{};
        for (std::size_t i = 0; i < localPoints.size(); ++i)
        {
            transformed[i] = TransformPoint(localPoints[i], model);
        }

        AppendLine(output, transformed[0], transformed[1], color);
        AppendLine(output, transformed[1], transformed[2], color);
        AppendLine(output, transformed[1], transformed[3], color);
        AppendLine(output, transformed[1], transformed[4], color);
        AppendLine(output, transformed[1], transformed[5], color);
        AppendLine(output, transformed[1], transformed[6], color);
    }

    void AppendPointLightGlyph(std::vector<SceneVertex>& output, const TransformState& transform, float range, const Mat4f& /*viewProj*/, const std::array<float, 4>& color)
    {
        const float radius = std::clamp(range * 0.08f, 0.25f, 1.4f);
        const Mat4f model = Multiply(Translation(Vec3f{ transform.position[0], transform.position[1], transform.position[2] }), Scale(Vec3f{ radius, radius, radius }));
        const std::array<Vec3f, 6> localPoints
        {
            Vec3f{ -1.0f, 0.0f, 0.0f },
            Vec3f{ 1.0f, 0.0f, 0.0f },
            Vec3f{ 0.0f, -1.0f, 0.0f },
            Vec3f{ 0.0f, 1.0f, 0.0f },
            Vec3f{ 0.0f, 0.0f, -1.0f },
            Vec3f{ 0.0f, 0.0f, 1.0f }
        };

        std::array<Vec4f, 6> transformed{};
        for (std::size_t i = 0; i < localPoints.size(); ++i)
        {
            transformed[i] = TransformPoint(localPoints[i], model);
        }

        AppendLine(output, transformed[0], transformed[1], color);
        AppendLine(output, transformed[2], transformed[3], color);
        AppendLine(output, transformed[4], transformed[5], color);
    }

    struct MaterialState
    {
        std::string shaderPath{};
        std::string baseColorTexture{};
        std::string normalTexture{};
        std::string metallicTexture{};
        std::string roughnessTexture{};
        std::string specularTexture{};
        std::array<float, 3> baseColorTint{ 0.8f, 0.8f, 0.8f };
        float roughnessFactor = 0.5f;
        float metallicFactor = 0.0f;
        float specularFactor = 0.5f;
        float brightness = 1.0f;
        float saturation = 1.0f;
        float normalStrength = 1.0f;
    };

    enum class TextureSemantic : std::uint8_t
    {
        BaseColor = 0,
        Normal = 1,
        Metallic = 2,
        Roughness = 3,
        Specular = 4
    };

    struct LightState
    {
        std::array<float, 3> color{ 1.0f, 1.0f, 1.0f };
        float intensity = 4.0f;
        float range = 8.0f;
        float sourceRadius = 1.0f;
        float falloff = 2.0f;
        float diffuseStrength = 1.0f;
        float specularStrength = 1.0f;
        float sunIntensity = 1.0f;
        float sunSize = 0.075f;
        float sunDiskSharpness = 0.75f;
    };

    struct SkyState
    {
        std::array<float, 3> horizonColor{ 0.68f, 0.82f, 0.98f };
        std::array<float, 3> groundColor{ 0.05f, 0.055f, 0.065f };
        float density = 1.0f;
        float haze = 0.25f;
        float sunsetStrength = 1.85f;
        float nightStrength = 1.40f;
        float twilightRange = 0.518f;
        float nightRange = 0.454f;
        float sunTintStrength = 0.72f;
    };

    struct SkyLightState
    {
        std::array<float, 3> color{ 0.45f, 0.65f, 1.0f };
        float intensity = 0.85f;
        std::array<float, 3> groundColor{ 0.06f, 0.07f, 0.08f };
    };

    struct DirectionalLightState
    {
        std::array<float, 3> color{ 1.0f, 0.985f, 0.94f };
        float intensity = 3.5f;
        float specularSoftness = 0.55f;
        float diffuseStrength = 1.0f;
        float specularStrength = 1.0f;
        float sunIntensity = 1.0f;
        float sunSize = 0.045f;
        float sunDiskSharpness = 0.75f;
    };


    enum class SceneNodeKind
    {
        EditorCamera = 0,
        SceneCamera = 1,
        PhysicsFloor = 2,
        StaticBox = 4,
        StaticMesh = 5,
        DirectionalLight = 6,
        PointLight = 7,
        SkyAtmosphere = 8,
        SkyLight = 9,
        PostProcessVolume = 10
    };

    enum class NodeMobility
    {
        Static = 0,
        Movable = 1
    };

    enum class PhysicsMotionQuality
    {
        Normal = 0,
        Precise = 1
    };

    struct PhysicsState
    {
        bool simulate = false;
        float mass = 1.0f;
        float friction = 0.45f;
        float restitution = 0.05f;
        float linearDamping = 0.05f;
        float angularDamping = 0.05f;
        // Mesh simulation is stable by default. Developers can turn this off when
        // they explicitly want a fully rotating rigid body.
        bool keepUpright = true;
        bool allowSleeping = true;
        float gravityFactor = 1.0f;
        PhysicsMotionQuality motionQuality = PhysicsMotionQuality::Normal;
        float maxLinearVelocity = 500.0f;
        float maxAngularVelocity = 2700.0f;
        int velocitySolverIterations = 0;
        int positionSolverIterations = 0;
    };

    enum class MeshCollisionMode
    {
        None = 0,
        SimpleBox = 1,
        CustomBox = 2,
        ComplexMesh = 3,
        CustomSphere = 4,
        CustomCapsule = 5
    };

    enum class StaticMeshPreviewMode
    {
        Solid = 0,
        Wireframe = 1
    };

    struct MeshCollisionSettings
    {
        MeshCollisionMode mode = MeshCollisionMode::None;
        std::array<float, 3> customBoxCenter{ 0.0f, 0.0f, 0.0f };
        std::array<float, 3> customShapeRotation{ 0.0f, 0.0f, 0.0f };
        std::array<float, 3> customBoxHalfExtent{ 0.5f, 0.5f, 0.5f };
        float customSphereRadius = 0.5f;
        float customCapsuleRadius = 0.35f;
        float customCapsuleHalfHeight = 0.75f;
        std::array<float, 3> defaultScale{ 1.0f, 1.0f, 1.0f };
        MaterialState defaultMaterial{};
        std::string defaultMaterialPresetName{};
        std::string defaultShaderPath{};
    };

    struct StaticMeshAssetStats
    {
        bool loaded = false;
        std::size_t submeshCount = 0;
        std::uint64_t vertexCount = 0;
        std::uint64_t triangleCount = 0;
        Bounds3f localBounds{};
        std::string error{};
    };

    using GameObjectId = std::uint64_t;
    inline constexpr GameObjectId kInvalidGameObjectId = 0;

    struct SceneNodeState
    {
        SceneNodeKind kind = SceneNodeKind::EditorCamera;
        std::string name{};
        TransformState transform{};
        std::string assetPath{};
        MaterialState material{};
        LightState light{};
        SkyState sky{};
        SkyLightState skyLight{};
        DirectionalLightState directionalLight{};
        PostProcessVolumeState postProcessVolume{};
        NodeMobility mobility = NodeMobility::Static;
        PhysicsState physics{};
        GameObjectId gameObjectId = kInvalidGameObjectId;
    };

    inline void SanitizeSceneNodeState(SceneNodeState& node)
    {
        const auto sanitize = [](float value, float fallback, float minimum, float maximum)
        {
            return std::isfinite(value) ? std::clamp(value, minimum, maximum) : fallback;
        };
        const auto sanitizeArray = [&sanitize](auto& values, float fallback, float minimum, float maximum)
        {
            for (float& value : values)
            {
                value = sanitize(value, fallback, minimum, maximum);
            }
        };

        const int kindIndex = std::clamp(static_cast<int>(node.kind), 0, 10);
        // Scene kind 3 was a removed legacy primitive. Keep old saved scenes loadable by
        // converting it to the remaining primitive cube type.
        node.kind = static_cast<SceneNodeKind>(kindIndex == 3
            ? static_cast<int>(SceneNodeKind::StaticBox)
            : kindIndex);
        node.mobility = static_cast<NodeMobility>(std::clamp(static_cast<int>(node.mobility), 0, 1));
        if (node.name.size() > 1024u * 1024u)
        {
            node.name.resize(1024u * 1024u);
        }
        if (node.assetPath.size() > 1024u * 1024u)
        {
            node.assetPath.resize(1024u * 1024u);
        }

        sanitizeArray(node.transform.position, 0.0f, -1000000.0f, 1000000.0f);
        sanitizeArray(node.transform.rotation, 0.0f, -1000000.0f, 1000000.0f);
        sanitizeArray(node.transform.scale, 1.0f, -10000.0f, 10000.0f);

        sanitizeArray(node.material.baseColorTint, 0.8f, 0.0f, 64.0f);
        node.material.roughnessFactor = sanitize(node.material.roughnessFactor, 0.5f, 0.0f, 1.0f);
        node.material.metallicFactor = sanitize(node.material.metallicFactor, 0.0f, 0.0f, 1.0f);
        node.material.specularFactor = sanitize(node.material.specularFactor, 0.5f, 0.0f, 1.0f);
        node.material.brightness = sanitize(node.material.brightness, 1.0f, 0.0f, 64.0f);
        node.material.saturation = sanitize(node.material.saturation, 1.0f, 0.0f, 64.0f);
        node.material.normalStrength = sanitize(node.material.normalStrength, 1.0f, 0.0f, 16.0f);

        sanitizeArray(node.light.color, 1.0f, 0.0f, 64.0f);
        node.light.intensity = sanitize(node.light.intensity, 4.0f, 0.0f, 1000000.0f);
        node.light.range = sanitize(node.light.range, 8.0f, 0.0f, 1000000.0f);
        node.light.sourceRadius = sanitize(node.light.sourceRadius, 1.0f, 0.0f, 10000.0f);
        node.light.falloff = sanitize(node.light.falloff, 2.0f, 0.0f, 16.0f);
        node.light.diffuseStrength = sanitize(node.light.diffuseStrength, 1.0f, 0.0f, 16.0f);
        node.light.specularStrength = sanitize(node.light.specularStrength, 1.0f, 0.0f, 16.0f);
        node.light.sunIntensity = sanitize(node.light.sunIntensity, 1.0f, 0.0f, 1000000.0f);
        node.light.sunSize = sanitize(node.light.sunSize, 0.075f, 0.0f, 1.0f);
        node.light.sunDiskSharpness = sanitize(node.light.sunDiskSharpness, 0.75f, 0.0f, 1.0f);

        sanitizeArray(node.sky.horizonColor, 1.0f, 0.0f, 64.0f);
        sanitizeArray(node.sky.groundColor, 0.0f, 0.0f, 64.0f);
        node.sky.density = sanitize(node.sky.density, 1.0f, 0.0f, 64.0f);
        node.sky.haze = sanitize(node.sky.haze, 0.25f, 0.0f, 64.0f);
        node.sky.sunsetStrength = sanitize(node.sky.sunsetStrength, 1.85f, 0.0f, 64.0f);
        node.sky.nightStrength = sanitize(node.sky.nightStrength, 1.40f, 0.0f, 64.0f);
        node.sky.twilightRange = sanitize(node.sky.twilightRange, 0.518f, 0.0f, 1.0f);
        node.sky.nightRange = sanitize(node.sky.nightRange, 0.454f, 0.0f, 1.0f);
        node.sky.sunTintStrength = sanitize(node.sky.sunTintStrength, 0.72f, 0.0f, 1.0f);

        sanitizeArray(node.skyLight.color, 1.0f, 0.0f, 64.0f);
        sanitizeArray(node.skyLight.groundColor, 0.06f, 0.0f, 64.0f);
        node.skyLight.intensity = sanitize(node.skyLight.intensity, 0.85f, 0.0f, 1000000.0f);

        sanitizeArray(node.directionalLight.color, 1.0f, 0.0f, 64.0f);
        node.directionalLight.intensity = sanitize(node.directionalLight.intensity, 3.5f, 0.0f, 1000000.0f);
        node.directionalLight.specularSoftness = sanitize(node.directionalLight.specularSoftness, 0.55f, 0.0f, 1.0f);
        node.directionalLight.diffuseStrength = sanitize(node.directionalLight.diffuseStrength, 1.0f, 0.0f, 16.0f);
        node.directionalLight.specularStrength = sanitize(node.directionalLight.specularStrength, 1.0f, 0.0f, 16.0f);
        node.directionalLight.sunIntensity = sanitize(node.directionalLight.sunIntensity, 1.0f, 0.0f, 1000000.0f);
        node.directionalLight.sunSize = sanitize(node.directionalLight.sunSize, 0.045f, 0.0f, 1.0f);
        node.directionalLight.sunDiskSharpness = sanitize(node.directionalLight.sunDiskSharpness, 0.75f, 0.0f, 1.0f);

        node.physics.mass = sanitize(node.physics.mass, 1.0f, 0.001f, 1000000.0f);
        node.physics.friction = sanitize(node.physics.friction, 0.45f, 0.0f, 4.0f);
        node.physics.restitution = sanitize(node.physics.restitution, 0.05f, 0.0f, 1.0f);
        node.physics.linearDamping = sanitize(node.physics.linearDamping, 0.05f, 0.0f, 100.0f);
        node.physics.angularDamping = sanitize(node.physics.angularDamping, 0.05f, 0.0f, 100.0f);
        node.physics.gravityFactor = sanitize(node.physics.gravityFactor, 1.0f, 0.0f, 4.0f);
        node.physics.motionQuality = static_cast<PhysicsMotionQuality>(std::clamp(
            static_cast<int>(node.physics.motionQuality),
            static_cast<int>(PhysicsMotionQuality::Normal),
            static_cast<int>(PhysicsMotionQuality::Precise)));
        node.physics.maxLinearVelocity = sanitize(node.physics.maxLinearVelocity, 500.0f, 0.0f, 10000.0f);
        node.physics.maxAngularVelocity = sanitize(node.physics.maxAngularVelocity, 2700.0f, 0.0f, 10000.0f);
        node.physics.velocitySolverIterations = std::clamp(node.physics.velocitySolverIterations, 0, 255);
        node.physics.positionSolverIterations = std::clamp(node.physics.positionSolverIterations, 0, 255);
        ClampPostProcessVolumeState(node.postProcessVolume);
    }

    struct EditorCameraNodeTag
    {
    };

    struct RuntimeOnlySceneNodeTag
    {
    };

    struct SelectedSceneNodeTag
    {
    };

    struct PrimarySelectedSceneNodeTag
    {
    };

    struct SelectionPivotSceneNodeTag
    {
    };

    struct PlaySessionTransformBackupComponent
    {
        TransformState transform{};
    };

    struct SceneNodeSnapshot
    {
        SceneNodeState state{};
        bool selected = false;
        bool primarySelected = false;
        bool pivotSelected = false;
        bool editorCamera = false;
        bool hasPlayBackup = false;
        TransformState playBackup{};
    };

    // Ordered, non-owning scene traversal data for read-only frame work. The
    // registry owns the SceneNodeState objects; this view only avoids repeating
    // registry traversal and lookup for every consumer of the current frame.
    struct SceneNodeViewSnapshotEntry
    {
        entt::entity entity = entt::null;
        const SceneNodeState* state = nullptr;
        int sceneIndex = -1;
    };

    inline bool IsEditorCameraSceneNode(const SceneNodeState& node)
    {
        return node.kind == SceneNodeKind::EditorCamera;
    }

    inline GameObjectId SceneNodeSortKey(const SceneNodeState& node)
    {
        if (IsEditorCameraSceneNode(node))
        {
            return 0;
        }

        return node.gameObjectId == kInvalidGameObjectId
            ? std::numeric_limits<GameObjectId>::max()
            : node.gameObjectId;
    }

    inline void SortSceneRegistry(entt::registry& registry)
    {
        registry.sort<SceneNodeState>([](const SceneNodeState& lhs, const SceneNodeState& rhs)
            {
                const GameObjectId lhsKey = SceneNodeSortKey(lhs);
                const GameObjectId rhsKey = SceneNodeSortKey(rhs);
                if (lhsKey != rhsKey)
                {
                    return lhsKey < rhsKey;
                }

                if (lhs.kind != rhs.kind)
                {
                    return static_cast<int>(lhs.kind) < static_cast<int>(rhs.kind);
                }

                return lhs.name < rhs.name;
            });
    }

    inline entt::entity CreateSceneNodeEntity(entt::registry& registry, SceneNodeState node)
    {
        SanitizeSceneNodeState(node);
        const entt::entity entity = registry.create();
        const bool editorCamera = IsEditorCameraSceneNode(node);
        if (editorCamera)
        {
            node.gameObjectId = 0;
        }

        registry.emplace<SceneNodeState>(entity, std::move(node));
        if (editorCamera)
        {
            registry.emplace<EditorCameraNodeTag>(entity);
        }
        return entity;
    }

    inline entt::entity PrimarySelectedSceneNodeEntity(const entt::registry& registry)
    {
        const auto primaryView = registry.view<const SceneNodeState, const SelectedSceneNodeTag, const PrimarySelectedSceneNodeTag>();
        if (primaryView.begin() != primaryView.end())
        {
            return *primaryView.begin();
        }

        const auto selectedView = registry.view<const SceneNodeState, const SelectedSceneNodeTag>();
        if (selectedView.begin() != selectedView.end())
        {
            return *selectedView.begin();
        }

        return entt::null;
    }

    inline entt::entity SelectionPivotSceneNodeEntity(const entt::registry& registry)
    {
        const auto pivotView = registry.view<const SceneNodeState, const SelectedSceneNodeTag, const SelectionPivotSceneNodeTag>();
        if (pivotView.begin() != pivotView.end())
        {
            return *pivotView.begin();
        }

        return PrimarySelectedSceneNodeEntity(registry);
    }

    inline entt::entity EditorCameraSceneNodeEntity(const entt::registry& registry)
    {
        const auto view = registry.view<const SceneNodeState, const EditorCameraNodeTag>();
        if (view.begin() != view.end())
        {
            return *view.begin();
        }

        return entt::null;
    }

    inline void BuildSceneNodeViewSnapshot(
        const entt::registry& registry,
        std::vector<SceneNodeViewSnapshotEntry>& outSnapshot)
    {
        outSnapshot.clear();
        const auto view = registry.view<const SceneNodeState>();
        outSnapshot.reserve(view.size());
        int sceneIndex = 0;
        view.each([&](const entt::entity entity, const SceneNodeState& node)
            {
                outSnapshot.push_back(SceneNodeViewSnapshotEntry{ entity, &node, sceneIndex++ });
            });
    }

    template <typename Func>
    void ForEachSceneNode(entt::registry& registry, Func&& func)
    {
        int index = 0;
        registry.view<SceneNodeState>().each([&](const entt::entity entity, SceneNodeState& node)
            {
                func(entity, node, index++);
            });
    }

    template <typename Func>
    void ForEachSceneNode(const entt::registry& registry, Func&& func)
    {
        int index = 0;
        registry.view<const SceneNodeState>().each([&](const entt::entity entity, const SceneNodeState& node)
            {
                func(entity, node, index++);
            });
    }

    inline int SceneNodeCount(const entt::registry& registry)
    {
        int count = 0;
        registry.view<const SceneNodeState>().each([&](const entt::entity, const SceneNodeState&)
            {
                ++count;
            });
        return count;
    }

    inline entt::entity SceneNodeEntityAtIndex(const entt::registry& registry, int index)
    {
        if (index < 0)
        {
            return entt::null;
        }

        entt::entity result = entt::null;
        ForEachSceneNode(registry, [&](const entt::entity entity, const SceneNodeState&, const int nodeIndex)
            {
                if (nodeIndex == index)
                {
                    result = entity;
                }
            });
        return result;
    }

    inline SceneNodeState* SceneNodeAtIndex(entt::registry& registry, int index)
    {
        const entt::entity entity = SceneNodeEntityAtIndex(registry, index);
        return entity != entt::null ? &registry.get<SceneNodeState>(entity) : nullptr;
    }

    inline const SceneNodeState* SceneNodeAtIndex(const entt::registry& registry, int index)
    {
        const entt::entity entity = SceneNodeEntityAtIndex(registry, index);
        return entity != entt::null ? &registry.get<const SceneNodeState>(entity) : nullptr;
    }

    inline int SceneNodeIndexOfEntity(const entt::registry& registry, entt::entity target)
    {
        if (target == entt::null || !registry.valid(target) || !registry.all_of<SceneNodeState>(target))
        {
            return -1;
        }

        int result = -1;
        ForEachSceneNode(registry, [&](const entt::entity entity, const SceneNodeState&, const int index)
            {
                if (entity == target)
                {
                    result = index;
                }
            });
        return result;
    }

    inline std::vector<SceneNodeState> CaptureSceneNodeStates(const entt::registry& registry)
    {
        std::vector<SceneNodeState> states;
        states.reserve(static_cast<std::size_t>(SceneNodeCount(registry)));
        ForEachSceneNode(registry, [&](const entt::entity, const SceneNodeState& node, const int)
            {
                states.push_back(node);
            });
        return states;
    }

    inline std::vector<SceneNodeSnapshot> CaptureSceneRegistrySnapshot(const entt::registry& registry)
    {
        std::vector<SceneNodeSnapshot> snapshots;
        snapshots.reserve(static_cast<std::size_t>(SceneNodeCount(registry)));
        ForEachSceneNode(registry, [&](const entt::entity entity, const SceneNodeState& node, const int)
            {
                SceneNodeSnapshot snapshot{};
                snapshot.state = node;
                snapshot.selected = registry.all_of<SelectedSceneNodeTag>(entity);
                snapshot.primarySelected = registry.all_of<PrimarySelectedSceneNodeTag>(entity);
                snapshot.pivotSelected = registry.all_of<SelectionPivotSceneNodeTag>(entity);
                snapshot.editorCamera = registry.all_of<EditorCameraNodeTag>(entity);
                if (const auto* backup = registry.try_get<PlaySessionTransformBackupComponent>(entity))
                {
                    snapshot.hasPlayBackup = true;
                    snapshot.playBackup = backup->transform;
                }
                snapshots.push_back(std::move(snapshot));
            });
        return snapshots;
    }

    inline void RestoreSceneRegistryFromSnapshot(entt::registry& registry, const std::vector<SceneNodeSnapshot>& snapshots)
    {
        registry.clear();
        for (const SceneNodeSnapshot& snapshot : snapshots)
        {
            const entt::entity entity = CreateSceneNodeEntity(registry, snapshot.state);
            if (snapshot.selected)
            {
                registry.emplace<SelectedSceneNodeTag>(entity);
            }
            if (snapshot.primarySelected)
            {
                registry.emplace<PrimarySelectedSceneNodeTag>(entity);
            }
            if (snapshot.pivotSelected)
            {
                registry.emplace<SelectionPivotSceneNodeTag>(entity);
            }
            if (snapshot.editorCamera && !registry.all_of<EditorCameraNodeTag>(entity))
            {
                registry.emplace<EditorCameraNodeTag>(entity);
            }
            if (snapshot.hasPlayBackup)
            {
                registry.emplace<PlaySessionTransformBackupComponent>(entity, PlaySessionTransformBackupComponent{ snapshot.playBackup });
            }
        }
        SortSceneRegistry(registry);
    }

    struct CameraState
    {
        std::array<float, 3> position{ 0.0f, 2.5f, -8.0f };
        float yawDegrees = 0.0f;
        float pitchDegrees = -2.0f;
        float moveSpeed = 7.5f;
        float lookSensitivity = 0.12f;
    };

    struct TransformSnapSettings
    {
        bool enabled = false;
        float translationStep = 0.5f;
        float rotationStepDegrees = 15.0f;
        float scaleStep = 0.1f;
    };

    struct EditorUndoState
    {
        std::uint64_t sequence = 0;
        std::vector<SceneNodeSnapshot> sceneNodes{};
        CameraState camera{};
    };

    struct StaticMeshEditorUndoState
    {
        std::uint64_t sequence = 0;
        std::string assetPath{};
        MeshCollisionSettings settings{};
    };

    enum class AppMode
    {
        Launcher,
        Loading,
        Editor
    };

    enum class LauncherSection
    {
        Projects,
        CreateProject,
        Settings
    };

    enum class StatsDisplayMode
    {
        Fps = 0,
        Ms = 1,
        FpsAndMs = 2
    };

    enum class ViewportMode
    {
        Edit = 0,
        Play = 1
    };

    enum class GizmoMode
    {
        Translate = 0,
        Rotate = 1,
        Scale = 2
    };

    enum class GizmoAxis
    {
        None = 0,
        X = 1,
        Y = 2,
        Z = 3
    };

    const char* StatsDisplayModeLabel(StatsDisplayMode mode)
    {
        switch (mode)
        {
        case StatsDisplayMode::Fps:
            return "FPS";
        case StatsDisplayMode::Ms:
            return "ms";
        case StatsDisplayMode::FpsAndMs:
            return "FPS + ms";
        default:
            return "FPS";
        }
    }

    const char* ViewportModeLabel(ViewportMode mode)
    {
        switch (mode)
        {
        case ViewportMode::Edit:
            return "Edit";
        case ViewportMode::Play:
            return "Play";
        default:
            return "Edit";
        }
    }

    const char* SceneNodeKindLabel(SceneNodeKind kind)
    {
        switch (kind)
        {
        case SceneNodeKind::EditorCamera:
            return "Editor Camera";
        case SceneNodeKind::SceneCamera:
            return "Camera";
        case SceneNodeKind::PhysicsFloor:
            return "Static Body";
        case SceneNodeKind::StaticBox:
            return "Cube";
        case SceneNodeKind::StaticMesh:
            return "Static Mesh";
        case SceneNodeKind::DirectionalLight:
            return "Directional Light";
        case SceneNodeKind::PointLight:
            return "Point Light";
        case SceneNodeKind::SkyAtmosphere:
            return "Sky Atmosphere";
        case SceneNodeKind::SkyLight:
            return "Sky Light";
        case SceneNodeKind::PostProcessVolume:
            return "Post Process Volume";
        default:
            return "Runtime Object";
        }
    }

    const char* NodeMobilityLabel(NodeMobility mobility)
    {
        switch (mobility)
        {
        case NodeMobility::Static:
            return "Static";
        case NodeMobility::Movable:
            return "Movable";
        default:
            return "Static";
        }
    }

    const char* PhysicsMotionQualityLabel(PhysicsMotionQuality quality)
    {
        switch (quality)
        {
        case PhysicsMotionQuality::Precise:
            return "Precise (fast objects)";
        case PhysicsMotionQuality::Normal:
        default:
            return "Normal";
        }
    }

    bool IsMaterialMeshNodeKind(SceneNodeKind kind)
    {
        return kind == SceneNodeKind::PhysicsFloor
            || kind == SceneNodeKind::StaticBox
            || kind == SceneNodeKind::StaticMesh;
    }

    bool IsPhysicsConfigurableNodeKind(SceneNodeKind kind)
    {
        return kind == SceneNodeKind::StaticBox
            || kind == SceneNodeKind::StaticMesh;
    }

    const char* GizmoModeLabel(GizmoMode mode)
    {
        switch (mode)
        {
        case GizmoMode::Translate:
            return "Translate";
        case GizmoMode::Rotate:
            return "Rotate";
        case GizmoMode::Scale:
            return "Scale";
        default:
            return "Translate";
        }
    }

    Vec3f GizmoAxisVector(GizmoAxis axis)
    {
        switch (axis)
        {
        case GizmoAxis::X:
            return Vec3f{ 1.0f, 0.0f, 0.0f };
        case GizmoAxis::Y:
            return Vec3f{ 0.0f, 1.0f, 0.0f };
        case GizmoAxis::Z:
            return Vec3f{ 0.0f, 0.0f, 1.0f };
        default:
            return Vec3f{};
        }
    }

    float DistanceToSegmentSquared(const ImVec2& point, const ImVec2& start, const ImVec2& end)
    {
        const float dx = end.x - start.x;
        const float dy = end.y - start.y;
        const float lengthSquared = dx * dx + dy * dy;
        if (lengthSquared <= 0.0001f)
        {
            const float px = point.x - start.x;
            const float py = point.y - start.y;
            return px * px + py * py;
        }

        const float t = std::clamp(((point.x - start.x) * dx + (point.y - start.y) * dy) / lengthSquared, 0.0f, 1.0f);
        const float projectionX = start.x + dx * t;
        const float projectionY = start.y + dy * t;
        const float px = point.x - projectionX;
        const float py = point.y - projectionY;
        return px * px + py * py;
    }

    namespace PhysicsLayers
    {
        static constexpr ObjectLayer NON_MOVING = 0;
        static constexpr ObjectLayer MOVING = 1;
        static constexpr ObjectLayer NO_COLLISION = 2;
        static constexpr ObjectLayer NUM_LAYERS = 3;
    }

