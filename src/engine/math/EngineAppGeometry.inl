    struct Vec3f
    {
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
    };

    Vec3f operator+(Vec3f lhs, const Vec3f& rhs)
    {
        lhs.x += rhs.x;
        lhs.y += rhs.y;
        lhs.z += rhs.z;
        return lhs;
    }

    Vec3f operator-(Vec3f lhs, const Vec3f& rhs)
    {
        lhs.x -= rhs.x;
        lhs.y -= rhs.y;
        lhs.z -= rhs.z;
        return lhs;
    }

    Vec3f operator*(Vec3f lhs, float scalar)
    {
        lhs.x *= scalar;
        lhs.y *= scalar;
        lhs.z *= scalar;
        return lhs;
    }

    Vec3f operator/(Vec3f lhs, float scalar)
    {
        lhs.x /= scalar;
        lhs.y /= scalar;
        lhs.z /= scalar;
        return lhs;
    }

    Vec3f& operator+=(Vec3f& lhs, const Vec3f& rhs)
    {
        lhs = lhs + rhs;
        return lhs;
    }

    Vec3f& operator-=(Vec3f& lhs, const Vec3f& rhs)
    {
        lhs = lhs - rhs;
        return lhs;
    }

    float Dot(const Vec3f& lhs, const Vec3f& rhs)
    {
        return lhs.x * rhs.x + lhs.y * rhs.y + lhs.z * rhs.z;
    }

    Vec3f Cross(const Vec3f& lhs, const Vec3f& rhs)
    {
        return Vec3f
        {
            lhs.y * rhs.z - lhs.z * rhs.y,
            lhs.z * rhs.x - lhs.x * rhs.z,
            lhs.x * rhs.y - lhs.y * rhs.x
        };
    }

    float LengthSquared(const Vec3f& value)
    {
        return Dot(value, value);
    }

    Vec3f Normalize(const Vec3f& value)
    {
        const float lengthSquared = LengthSquared(value);
        if (!std::isfinite(lengthSquared) || lengthSquared <= 0.000001f)
        {
            return Vec3f{};
        }

        const float inverseLength = 1.0f / std::sqrt(lengthSquared);
        return Vec3f
        {
            value.x * inverseLength,
            value.y * inverseLength,
            value.z * inverseLength
        };
    }

    Vec3f ComponentWiseMultiply(const Vec3f& lhs, const Vec3f& rhs)
    {
        return Vec3f
        {
            lhs.x * rhs.x,
            lhs.y * rhs.y,
            lhs.z * rhs.z
        };
    }

    Vec3f GetCameraForward(float yawDegrees, float pitchDegrees)
    {
        constexpr float kPi = 3.14159265358979323846f;
        if (!std::isfinite(yawDegrees))
        {
            yawDegrees = 0.0f;
        }
        if (!std::isfinite(pitchDegrees))
        {
            pitchDegrees = 0.0f;
        }
        pitchDegrees = std::clamp(pitchDegrees, -89.0f, 89.0f);
        const float yawRadians = yawDegrees * kPi / 180.0f;
        const float pitchRadians = pitchDegrees * kPi / 180.0f;

        const float cosPitch = std::cos(pitchRadians);
        return Normalize(Vec3f
            {
                std::sin(yawRadians) * cosPitch,
                std::sin(pitchRadians),
                std::cos(yawRadians) * cosPitch
            });
    }

    struct Vec4f
    {
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
        float w = 1.0f;
    };

    struct Mat4f
    {
        float m[4][4]{};
    };

    struct SceneVertex
    {
        std::array<float, 4> position{};
        std::array<float, 4> normal{};
        std::array<float, 4> color{};
    };

    Mat4f Identity()
    {
        Mat4f result{};
        result.m[0][0] = 1.0f;
        result.m[1][1] = 1.0f;
        result.m[2][2] = 1.0f;
        result.m[3][3] = 1.0f;
        return result;
    }

    Mat4f Multiply(const Mat4f& lhs, const Mat4f& rhs)
    {
        Mat4f result{};
        for (int row = 0; row < 4; ++row)
        {
            for (int col = 0; col < 4; ++col)
            {
                result.m[row][col] =
                    lhs.m[row][0] * rhs.m[0][col] +
                    lhs.m[row][1] * rhs.m[1][col] +
                    lhs.m[row][2] * rhs.m[2][col] +
                    lhs.m[row][3] * rhs.m[3][col];
            }
        }
        return result;
    }

    Mat4f Translation(const Vec3f& value)
    {
        Mat4f result = Identity();
        result.m[0][3] = value.x;
        result.m[1][3] = value.y;
        result.m[2][3] = value.z;
        return result;
    }

    Mat4f Scale(const Vec3f& value)
    {
        Mat4f result{};
        result.m[0][0] = value.x;
        result.m[1][1] = value.y;
        result.m[2][2] = value.z;
        result.m[3][3] = 1.0f;
        return result;
    }

    Mat4f RotationX(float degrees)
    {
        constexpr float kPi = 3.14159265358979323846f;
        const float radians = degrees * kPi / 180.0f;
        const float c = std::cos(radians);
        const float s = std::sin(radians);
        Mat4f result = Identity();
        result.m[1][1] = c;
        result.m[1][2] = s;
        result.m[2][1] = -s;
        result.m[2][2] = c;
        return result;
    }

    Mat4f RotationY(float degrees)
    {
        constexpr float kPi = 3.14159265358979323846f;
        const float radians = degrees * kPi / 180.0f;
        const float c = std::cos(radians);
        const float s = std::sin(radians);
        Mat4f result = Identity();
        result.m[0][0] = c;
        result.m[0][2] = s;
        result.m[2][0] = -s;
        result.m[2][2] = c;
        return result;
    }

    Mat4f RotationZ(float degrees)
    {
        constexpr float kPi = 3.14159265358979323846f;
        const float radians = degrees * kPi / 180.0f;
        const float c = std::cos(radians);
        const float s = std::sin(radians);
        Mat4f result = Identity();
        result.m[0][0] = c;
        result.m[0][1] = s;
        result.m[1][0] = -s;
        result.m[1][1] = c;
        return result;
    }

    Mat4f PerspectiveFovLH(float fovYDegrees, float aspect, float zNear, float zFar)
    {
        constexpr float kPi = 3.14159265358979323846f;
        if (!std::isfinite(fovYDegrees))
        {
            fovYDegrees = 60.0f;
        }
        if (!std::isfinite(aspect) || aspect <= 0.0001f)
        {
            aspect = 1.0f;
        }
        if (!std::isfinite(zNear) || zNear <= 0.0001f)
        {
            zNear = 0.1f;
        }
        if (!std::isfinite(zFar) || zFar <= zNear + 0.0001f)
        {
            zFar = zNear + 1000.0f;
        }
        fovYDegrees = std::clamp(fovYDegrees, 1.0f, 179.0f);
        const float fovYRadians = fovYDegrees * kPi / 180.0f;
        const float yScale = 1.0f / std::tan(fovYRadians * 0.5f);
        const float xScale = yScale / aspect;

        Mat4f result{};
        result.m[0][0] = xScale;
        result.m[1][1] = yScale;
        result.m[2][2] = zFar / (zFar - zNear);
        result.m[2][3] = (-zNear * zFar) / (zFar - zNear);
        result.m[3][2] = 1.0f;
        return result;
    }

    Mat4f PerspectiveFovLHReverseZ(float fovYDegrees, float aspect, float zNear, float zFar)
    {
        constexpr float kPi = 3.14159265358979323846f;
        if (!std::isfinite(fovYDegrees))
        {
            fovYDegrees = 60.0f;
        }
        if (!std::isfinite(aspect) || aspect <= 0.0001f)
        {
            aspect = 1.0f;
        }
        if (!std::isfinite(zNear) || zNear <= 0.0001f)
        {
            zNear = 0.1f;
        }
        if (!std::isfinite(zFar) || zFar <= zNear + 0.0001f)
        {
            zFar = zNear + 1000.0f;
        }
        fovYDegrees = std::clamp(fovYDegrees, 1.0f, 179.0f);
        const float fovYRadians = fovYDegrees * kPi / 180.0f;
        const float yScale = 1.0f / std::tan(fovYRadians * 0.5f);
        const float xScale = yScale / aspect;

        Mat4f result{};
        result.m[0][0] = xScale;
        result.m[1][1] = yScale;
        result.m[2][2] = zNear / (zNear - zFar);
        result.m[2][3] = (zNear * zFar) / (zFar - zNear);
        result.m[3][2] = 1.0f;
        return result;
    }

    Mat4f LookAtLH(const Vec3f& eye, const Vec3f& target, const Vec3f& up)
    {
        const Vec3f safeEye = (std::isfinite(eye.x) && std::isfinite(eye.y) && std::isfinite(eye.z))
            ? eye
            : Vec3f{};
        const Vec3f safeTarget = (std::isfinite(target.x) && std::isfinite(target.y) && std::isfinite(target.z))
            ? target
            : safeEye + Vec3f{ 0.0f, 0.0f, 1.0f };
        Vec3f zAxis = Normalize(safeTarget - safeEye);
        if (LengthSquared(zAxis) <= 0.000001f)
        {
            zAxis = Vec3f{ 0.0f, 0.0f, 1.0f };
        }

        Vec3f safeUp = (std::isfinite(up.x) && std::isfinite(up.y) && std::isfinite(up.z))
            ? up
            : Vec3f{ 0.0f, 1.0f, 0.0f };
        Vec3f xAxis = Normalize(Cross(safeUp, zAxis));
        if (LengthSquared(xAxis) <= 0.000001f)
        {
            safeUp = std::abs(zAxis.y) < 0.999f
                ? Vec3f{ 0.0f, 1.0f, 0.0f }
                : Vec3f{ 1.0f, 0.0f, 0.0f };
            xAxis = Normalize(Cross(safeUp, zAxis));
        }
        const Vec3f yAxis = Normalize(Cross(zAxis, xAxis));

        Mat4f result = Identity();
        result.m[0][0] = xAxis.x;
        result.m[0][1] = xAxis.y;
        result.m[0][2] = xAxis.z;
        result.m[1][0] = yAxis.x;
        result.m[1][1] = yAxis.y;
        result.m[1][2] = yAxis.z;
        result.m[2][0] = zAxis.x;
        result.m[2][1] = zAxis.y;
        result.m[2][2] = zAxis.z;
        result.m[0][3] = -Dot(xAxis, safeEye);
        result.m[1][3] = -Dot(yAxis, safeEye);
        result.m[2][3] = -Dot(zAxis, safeEye);
        return result;
    }

    Vec4f TransformPoint(const Vec3f& value, const Mat4f& matrix)
    {
        return Vec4f
        {
            value.x * matrix.m[0][0] + value.y * matrix.m[0][1] + value.z * matrix.m[0][2] + matrix.m[0][3],
            value.x * matrix.m[1][0] + value.y * matrix.m[1][1] + value.z * matrix.m[1][2] + matrix.m[1][3],
            value.x * matrix.m[2][0] + value.y * matrix.m[2][1] + value.z * matrix.m[2][2] + matrix.m[2][3],
            value.x * matrix.m[3][0] + value.y * matrix.m[3][1] + value.z * matrix.m[3][2] + matrix.m[3][3]
        };
    }

    Vec3f TransformVector(const Vec3f& value, const Mat4f& matrix)
    {
        return Vec3f
        {
            value.x * matrix.m[0][0] + value.y * matrix.m[0][1] + value.z * matrix.m[0][2],
            value.x * matrix.m[1][0] + value.y * matrix.m[1][1] + value.z * matrix.m[1][2],
            value.x * matrix.m[2][0] + value.y * matrix.m[2][1] + value.z * matrix.m[2][2]
        };
    }

    std::array<float, 4> MakeColor(float r, float g, float b, float a = 1.0f)
    {
        return { r, g, b, a };
    }

    const std::array<Vec3f, 8> kUnitCubeCorners
    {
        Vec3f{ -0.5f, -0.5f, -0.5f },
        Vec3f{ -0.5f,  0.5f, -0.5f },
        Vec3f{  0.5f,  0.5f, -0.5f },
        Vec3f{  0.5f, -0.5f, -0.5f },
        Vec3f{ -0.5f, -0.5f,  0.5f },
        Vec3f{ -0.5f,  0.5f,  0.5f },
        Vec3f{  0.5f,  0.5f,  0.5f },
        Vec3f{  0.5f, -0.5f,  0.5f }
    };

    const std::array<std::array<int, 3>, 12> kCubeTriangles
    {
        std::array<int, 3>{ 0, 1, 2 },
        std::array<int, 3>{ 0, 2, 3 },
        std::array<int, 3>{ 4, 6, 5 },
        std::array<int, 3>{ 4, 7, 6 },
        std::array<int, 3>{ 4, 5, 1 },
        std::array<int, 3>{ 4, 1, 0 },
        std::array<int, 3>{ 3, 2, 6 },
        std::array<int, 3>{ 3, 6, 7 },
        std::array<int, 3>{ 1, 5, 6 },
        std::array<int, 3>{ 1, 6, 2 },
        std::array<int, 3>{ 4, 0, 3 },
        std::array<int, 3>{ 4, 3, 7 }
    };

    const std::array<std::array<int, 2>, 12> kCubeEdges
    {
        std::array<int, 2>{ 0, 1 },
        std::array<int, 2>{ 1, 2 },
        std::array<int, 2>{ 2, 3 },
        std::array<int, 2>{ 3, 0 },
        std::array<int, 2>{ 4, 5 },
        std::array<int, 2>{ 5, 6 },
        std::array<int, 2>{ 6, 7 },
        std::array<int, 2>{ 7, 4 },
        std::array<int, 2>{ 0, 4 },
        std::array<int, 2>{ 1, 5 },
        std::array<int, 2>{ 2, 6 },
        std::array<int, 2>{ 3, 7 }
    };

    const std::array<std::array<int, 4>, 6> kCubeFaces
    {
        std::array<int, 4>{ 0, 1, 2, 3 },
        std::array<int, 4>{ 4, 7, 6, 5 },
        std::array<int, 4>{ 0, 4, 5, 1 },
        std::array<int, 4>{ 3, 2, 6, 7 },
        std::array<int, 4>{ 1, 5, 6, 2 },
        std::array<int, 4>{ 0, 3, 7, 4 }
    };

    const std::array<Vec3f, 6> kCubeFaceNormals
    {
        Vec3f{ 0.0f, 0.0f, -1.0f },
        Vec3f{ 0.0f, 0.0f, 1.0f },
        Vec3f{ -1.0f, 0.0f, 0.0f },
        Vec3f{ 1.0f, 0.0f, 0.0f },
        Vec3f{ 0.0f, 1.0f, 0.0f },
        Vec3f{ 0.0f, -1.0f, 0.0f }
    };

    void AppendVertex(std::vector<SceneVertex>& output, const Vec4f& position, const Vec3f& normal, const std::array<float, 4>& color)
    {
        output.push_back(SceneVertex{
            { position.x, position.y, position.z, position.w },
            { normal.x, normal.y, normal.z, 0.0f },
            color });
    }

    void AppendLine(std::vector<SceneVertex>& output, const Vec3f& start, const Vec3f& end, const Mat4f& /*viewProj*/, const std::array<float, 4>& color)
    {
        AppendVertex(output, Vec4f{ start.x, start.y, start.z, 1.0f }, Vec3f{}, color);
        AppendVertex(output, Vec4f{ end.x, end.y, end.z, 1.0f }, Vec3f{}, color);
    }

    void AppendLine(std::vector<SceneVertex>& output, const Vec4f& start, const Vec4f& end, const std::array<float, 4>& color)
    {
        AppendVertex(output, start, Vec3f{}, color);
        AppendVertex(output, end, Vec3f{}, color);
    }

    void AppendCube(std::vector<SceneVertex>& output, const Mat4f& model, const Mat4f& /*viewProj*/, const std::array<float, 4>& color)
    {
        std::array<Vec4f, kUnitCubeCorners.size()> transformedCorners{};
        for (std::size_t cornerIndex = 0; cornerIndex < kUnitCubeCorners.size(); ++cornerIndex)
        {
            transformedCorners[cornerIndex] = TransformPoint(kUnitCubeCorners[cornerIndex], model);
        }

        std::array<Vec3f, kCubeFaceNormals.size()> transformedNormals{};
        for (std::size_t faceIndex = 0; faceIndex < kCubeFaceNormals.size(); ++faceIndex)
        {
            transformedNormals[faceIndex] = Normalize(TransformVector(kCubeFaceNormals[faceIndex], model));
        }

        for (std::size_t faceIndex = 0; faceIndex < kCubeFaces.size(); ++faceIndex)
        {
            const auto& face = kCubeFaces[faceIndex];
            const Vec3f& faceNormal = transformedNormals[faceIndex];

            AppendVertex(output, transformedCorners[static_cast<std::size_t>(face[0])], faceNormal, color);
            AppendVertex(output, transformedCorners[static_cast<std::size_t>(face[1])], faceNormal, color);
            AppendVertex(output, transformedCorners[static_cast<std::size_t>(face[2])], faceNormal, color);

            AppendVertex(output, transformedCorners[static_cast<std::size_t>(face[0])], faceNormal, color);
            AppendVertex(output, transformedCorners[static_cast<std::size_t>(face[2])], faceNormal, color);
            AppendVertex(output, transformedCorners[static_cast<std::size_t>(face[3])], faceNormal, color);
        }
    }

    void AppendWireCube(std::vector<SceneVertex>& output, const Mat4f& model, const Mat4f& /*viewProj*/, const std::array<float, 4>& color)
    {
        std::array<Vec4f, kUnitCubeCorners.size()> transformedCorners{};
        for (std::size_t cornerIndex = 0; cornerIndex < kUnitCubeCorners.size(); ++cornerIndex)
        {
            transformedCorners[cornerIndex] = TransformPoint(kUnitCubeCorners[cornerIndex], model);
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

    bool ProjectToViewport(const Vec3f& point, const Mat4f& viewProj, const ImVec2& viewportPos, const ImVec2& viewportSize, ImVec2& outScreen)
    {
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)
            || !std::isfinite(viewportPos.x) || !std::isfinite(viewportPos.y)
            || !std::isfinite(viewportSize.x) || !std::isfinite(viewportSize.y)
            || viewportSize.x <= 0.0f || viewportSize.y <= 0.0f)
        {
            return false;
        }

        const Vec4f clip = TransformPoint(point, viewProj);
        if (!std::isfinite(clip.x) || !std::isfinite(clip.y) || !std::isfinite(clip.z) || !std::isfinite(clip.w)
            || clip.w <= 0.0001f)
        {
            return false;
        }

        const float ndcX = clip.x / clip.w;
        const float ndcY = clip.y / clip.w;
        const float ndcZ = clip.z / clip.w;
        if (!std::isfinite(ndcX) || !std::isfinite(ndcY) || !std::isfinite(ndcZ)
            || ndcX < -1.2f || ndcX > 1.2f || ndcY < -1.2f || ndcY > 1.2f || ndcZ < 0.0f || ndcZ > 1.0f)
        {
            return false;
        }

        outScreen.x = viewportPos.x + (ndcX * 0.5f + 0.5f) * viewportSize.x;
        outScreen.y = viewportPos.y + (1.0f - (ndcY * 0.5f + 0.5f)) * viewportSize.y;
        return true;
    }

    float Cross2D(const ImVec2& origin, const ImVec2& a, const ImVec2& b)
    {
        return (a.x - origin.x) * (b.y - origin.y) - (a.y - origin.y) * (b.x - origin.x);
    }

    std::vector<ImVec2> BuildConvexHull(std::vector<ImVec2> points)
    {
        if (points.size() <= 2)
        {
            return points;
        }

        std::sort(points.begin(), points.end(), [](const ImVec2& lhs, const ImVec2& rhs)
            {
                if (lhs.x == rhs.x)
                {
                    return lhs.y < rhs.y;
                }
                return lhs.x < rhs.x;
            });

        points.erase(std::unique(points.begin(), points.end(), [](const ImVec2& lhs, const ImVec2& rhs)
            {
                return std::abs(lhs.x - rhs.x) < 0.5f && std::abs(lhs.y - rhs.y) < 0.5f;
            }), points.end());

        if (points.size() <= 2)
        {
            return points;
        }

        std::vector<ImVec2> hull;
        hull.reserve(points.size() * 2);
        for (const ImVec2& point : points)
        {
            while (hull.size() >= 2 && Cross2D(hull[hull.size() - 2], hull.back(), point) <= 0.0f)
            {
                hull.pop_back();
            }
            hull.push_back(point);
        }

        const std::size_t lowerSize = hull.size();
        for (auto it = points.rbegin() + 1; it != points.rend(); ++it)
        {
            while (hull.size() > lowerSize && Cross2D(hull[hull.size() - 2], hull.back(), *it) <= 0.0f)
            {
                hull.pop_back();
            }
            hull.push_back(*it);
        }

        if (!hull.empty())
        {
            hull.pop_back();
        }
        return hull;
    }

