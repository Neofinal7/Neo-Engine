// ============================================================================
// Neo Engine - Scene Editing, AI-Native Reflection, Introspection & Simulation
//
// This subsystem provides a universal, project-agnostic API for scene node
// manipulation, deep introspection (JSON summaries & hierarchy dumps), key-path
// property reflection, spatial queries, and full simulation lifecycle management.
//
// Included directly inside EngineAppImpl.
// ============================================================================

        // --------------------------------------------------------------------
        // Section 1: Validation & Scene Node Defaults
        // --------------------------------------------------------------------

        bool IsBuiltinSceneNodeIndex(int index) const
        {
            return index >= 0 && index < kBuiltinSceneNodeCount;
        }

        bool IsSceneNodeRemovable(int index) const
        {
            return IsValidSceneNodeIndex(index) && !IsBuiltinSceneNodeIndex(index);
        }

        MaterialState DefaultMaterialState() const
        {
            MaterialState material{};
            material.shaderPath = DefaultShaderRelativePath();
            return material;
        }

        NodeMobility DefaultMobility(SceneNodeKind kind) const
        {
            (void)kind;
            return NodeMobility::Static;
        }

        PhysicsState DefaultPhysicsState(SceneNodeKind kind) const
        {
            PhysicsState physics{};
            physics.keepUpright = kind == SceneNodeKind::StaticBox || kind == SceneNodeKind::StaticMesh;
            return physics;
        }

        LightState DefaultLightState(SceneNodeKind kind) const
        {
            LightState light{};
            if (kind == SceneNodeKind::DirectionalLight)
            {
                light.intensity = 0.0f;
                light.range = 0.0f;
            }
            else if (kind == SceneNodeKind::PointLight)
            {
                light.intensity = 8.0f;
                light.range = 10.0f;
                light.sourceRadius = 1.0f;
                light.falloff = 2.0f;
            }
            else if (kind == SceneNodeKind::SkyAtmosphere)
            {
                light.color = { 0.12f, 0.35f, 0.90f };
                light.intensity = 1.25f;
                light.range = 0.0f;
            }
            return light;
        }

        SkyLightState DefaultSkyLightState() const
        {
            return SkyLightState{};
        }

        // --------------------------------------------------------------------
        // Section 2: Edit Transactions & Undo/Redo
        // --------------------------------------------------------------------

        void BeginSceneEditTransaction()
        {
            if (sceneEditTransactionActive_)
            {
                return;
            }

            PushUndoSnapshot();
            sceneEditTransactionActive_ = true;
        }

        void EndSceneEditTransactionIfIdle()
        {
            if (!sceneEditTransactionActive_)
            {
                return;
            }

            if (!ImGui::IsAnyItemActive() && (!showEditorOverlays_ || !ImGuizmo::IsUsing()))
            {
                sceneEditTransactionActive_ = false;
            }
        }

        bool UndoMostRecentEditorChange()
        {
            const std::uint64_t sceneSequence = undoStack_.empty() ? 0 : undoStack_.back().sequence;
            const std::uint64_t staticMeshSequence = staticMeshEditorUndoStack_.empty() ? 0 : staticMeshEditorUndoStack_.back().sequence;
            if (sceneSequence == 0 && staticMeshSequence == 0)
            {
                return false;
            }

            if (staticMeshSequence > sceneSequence)
            {
                return UndoLastStaticMeshEditorChange();
            }

            return UndoLastEditorChange();
        }

        // --------------------------------------------------------------------
        // Section 3: Semantic Scene Queries & Spatial Lookups (AI-Native)
        // --------------------------------------------------------------------

        int FindSceneNodeByName(std::string_view name) const
        {
            int foundIndex = -1;
            ForEachSceneNode(sceneRegistry_, [&](const entt::entity, const SceneNodeState& node, const int index)
                {
                    if (foundIndex < 0 && node.name == name)
                    {
                        foundIndex = index;
                    }
                });
            return foundIndex;
        }

        int FindSceneNodeByGameObjectId(GameObjectId id) const
        {
            if (id == kInvalidGameObjectId)
            {
                return -1;
            }

            int foundIndex = -1;
            ForEachSceneNode(sceneRegistry_, [&](const entt::entity, const SceneNodeState& node, const int index)
                {
                    if (foundIndex < 0 && node.gameObjectId == id)
                    {
                        foundIndex = index;
                    }
                });
            return foundIndex;
        }

        std::vector<int> FindSceneNodesByKind(SceneNodeKind kind) const
        {
            std::vector<int> results;
            ForEachSceneNode(sceneRegistry_, [&](const entt::entity, const SceneNodeState& node, const int index)
                {
                    if (node.kind == kind)
                    {
                        results.push_back(index);
                    }
                });
            return results;
        }

        std::vector<int> FindSceneNodesByAsset(std::string_view assetPath) const
        {
            std::vector<int> results;
            const std::string normalizedAsset = ToLowerAsciiCopy(std::string(assetPath));
            ForEachSceneNode(sceneRegistry_, [&](const entt::entity, const SceneNodeState& node, const int index)
                {
                    if (ToLowerAsciiCopy(node.assetPath) == normalizedAsset)
                    {
                        results.push_back(index);
                    }
                });
            return results;
        }

        std::vector<int> FindSceneNodesInRadius(const Vec3f& center, float radius) const
        {
            std::vector<int> results;
            const float radiusSq = radius * radius;
            ForEachSceneNode(sceneRegistry_, [&](const entt::entity, const SceneNodeState& node, const int index)
                {
                    if (!IsUserFacingSceneNodeIndex(index))
                    {
                        return;
                    }
                    const float dx = node.transform.position[0] - center.x;
                    const float dy = node.transform.position[1] - center.y;
                    const float dz = node.transform.position[2] - center.z;
                    if ((dx * dx + dy * dy + dz * dz) <= radiusSq)
                    {
                        results.push_back(index);
                    }
                });
            return results;
        }

        Bounds3f ComputeSceneBoundingBox() const
        {
            Bounds3f sceneBounds{};
            ForEachSceneNode(sceneRegistry_, [&](const entt::entity, const SceneNodeState& node, const int index)
                {
                    if (!IsUserFacingSceneNodeIndex(index))
                    {
                        return;
                    }
                    ExpandBounds(sceneBounds, Vec3f{ node.transform.position[0], node.transform.position[1], node.transform.position[2] });
                });
            return sceneBounds;
        }

        bool GetSceneNodeStateCopy(int index, SceneNodeState& outNode) const
        {
            if (!IsValidSceneNodeIndex(index))
            {
                return false;
            }
            const entt::entity entity = SceneNodeEntityAtIndex(sceneRegistry_, index);
            if (entity == entt::null)
            {
                return false;
            }
            const SceneNodeState* node = sceneRegistry_.try_get<const SceneNodeState>(entity);
            if (node == nullptr)
            {
                return false;
            }
            outNode = *node;
            return true;
        }

        // --------------------------------------------------------------------
        // Section 4: AI-Native JSON Introspection & State Dumps
        // --------------------------------------------------------------------

        static std::string EscapeJsonString(std::string_view input)
        {
            std::string output;
            output.reserve(input.size() + 16);
            for (const char ch : input)
            {
                switch (ch)
                {
                case '"': output += "\\\""; break;
                case '\\': output += "\\\\"; break;
                case '\b': output += "\\b"; break;
                case '\f': output += "\\f"; break;
                case '\n': output += "\\n"; break;
                case '\r': output += "\\r"; break;
                case '\t': output += "\\t"; break;
                default:
                    if (static_cast<unsigned char>(ch) < 0x20)
                    {
                        char buf[8];
                        std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(static_cast<unsigned char>(ch)));
                        output += buf;
                    }
                    else
                    {
                        output += ch;
                    }
                    break;
                }
            }
            return output;
        }

        static const char* SceneNodeKindToString(SceneNodeKind kind)
        {
            switch (kind)
            {
            case SceneNodeKind::EditorCamera: return "EditorCamera";
            case SceneNodeKind::SceneCamera: return "SceneCamera";
            case SceneNodeKind::PhysicsFloor: return "PhysicsFloor";
            case SceneNodeKind::StaticBox: return "StaticBox";
            case SceneNodeKind::StaticMesh: return "StaticMesh";
            case SceneNodeKind::DirectionalLight: return "DirectionalLight";
            case SceneNodeKind::PointLight: return "PointLight";
            case SceneNodeKind::SkyAtmosphere: return "SkyAtmosphere";
            case SceneNodeKind::SkyLight: return "SkyLight";
            case SceneNodeKind::PostProcessVolume: return "PostProcessVolume";
            default: return "Unknown";
            }
        }

        static SceneNodeKind StringToSceneNodeKind(std::string_view str)
        {
            const std::string lower = ToLowerAsciiCopy(std::string(str));
            if (lower == "editorcamera") return SceneNodeKind::EditorCamera;
            if (lower == "scenecamera" || lower == "camera") return SceneNodeKind::SceneCamera;
            if (lower == "physicsfloor" || lower == "floor") return SceneNodeKind::PhysicsFloor;
            if (lower == "staticbox" || lower == "box" || lower == "cube") return SceneNodeKind::StaticBox;
            if (lower == "staticmesh" || lower == "mesh") return SceneNodeKind::StaticMesh;
            if (lower == "directionallight" || lower == "sun") return SceneNodeKind::DirectionalLight;
            if (lower == "pointlight" || lower == "light") return SceneNodeKind::PointLight;
            if (lower == "skyatmosphere" || lower == "atmosphere" || lower == "sky") return SceneNodeKind::SkyAtmosphere;
            if (lower == "skylight") return SceneNodeKind::SkyLight;
            if (lower == "postprocessvolume" || lower == "postprocess") return SceneNodeKind::PostProcessVolume;
            return SceneNodeKind::StaticBox;
        }

        std::string DumpSceneNodeJson(int index) const
        {
            if (!IsValidSceneNodeIndex(index))
            {
                return "{}";
            }

            const entt::entity entity = SceneNodeEntityAtIndex(sceneRegistry_, index);
            if (entity == entt::null)
            {
                return "{}";
            }

            const SceneNodeState* nodePtr = sceneRegistry_.try_get<const SceneNodeState>(entity);
            if (nodePtr == nullptr)
            {
                return "{}";
            }

            const SceneNodeState& node = *nodePtr;
            std::ostringstream ss;
            ss << std::fixed << std::setprecision(4);
            ss << "{\n";
            ss << "  \"index\": " << index << ",\n";
            ss << "  \"gameObjectId\": " << node.gameObjectId << ",\n";
            ss << "  \"name\": \"" << EscapeJsonString(node.name) << "\",\n";
            ss << "  \"kind\": \"" << SceneNodeKindToString(node.kind) << "\",\n";
            ss << "  \"mobility\": \"" << (node.mobility == NodeMobility::Movable ? "Movable" : "Static") << "\",\n";
            ss << "  \"assetPath\": \"" << EscapeJsonString(node.assetPath) << "\",\n";
            ss << "  \"transform\": {\n";
            ss << "    \"position\": [" << node.transform.position[0] << ", " << node.transform.position[1] << ", " << node.transform.position[2] << "],\n";
            ss << "    \"rotation\": [" << node.transform.rotation[0] << ", " << node.transform.rotation[1] << ", " << node.transform.rotation[2] << "],\n";
            ss << "    \"scale\": [" << node.transform.scale[0] << ", " << node.transform.scale[1] << ", " << node.transform.scale[2] << "]\n";
            ss << "  },\n";
            ss << "  \"material\": {\n";
            ss << "    \"shaderPath\": \"" << EscapeJsonString(node.material.shaderPath) << "\",\n";
            ss << "    \"baseColorTint\": [" << node.material.baseColorTint[0] << ", " << node.material.baseColorTint[1] << ", " << node.material.baseColorTint[2] << "],\n";
            ss << "    \"roughness\": " << node.material.roughnessFactor << ",\n";
            ss << "    \"metallic\": " << node.material.metallicFactor << ",\n";
            ss << "    \"specular\": " << node.material.specularFactor << ",\n";
            ss << "    \"brightness\": " << node.material.brightness << ",\n";
            ss << "    \"saturation\": " << node.material.saturation << ",\n";
            ss << "    \"normalStrength\": " << node.material.normalStrength << ",\n";
            ss << "    \"baseColorTexture\": \"" << EscapeJsonString(node.material.baseColorTexture) << "\",\n";
            ss << "    \"normalTexture\": \"" << EscapeJsonString(node.material.normalTexture) << "\",\n";
            ss << "    \"metallicTexture\": \"" << EscapeJsonString(node.material.metallicTexture) << "\",\n";
            ss << "    \"roughnessTexture\": \"" << EscapeJsonString(node.material.roughnessTexture) << "\",\n";
            ss << "    \"specularTexture\": \"" << EscapeJsonString(node.material.specularTexture) << "\"\n";
            ss << "  },\n";
            ss << "  \"physics\": {\n";
            ss << "    \"simulate\": " << (node.physics.simulate ? "true" : "false") << ",\n";
            ss << "    \"mass\": " << node.physics.mass << ",\n";
            ss << "    \"friction\": " << node.physics.friction << ",\n";
            ss << "    \"restitution\": " << node.physics.restitution << ",\n";
            ss << "    \"linearDamping\": " << node.physics.linearDamping << ",\n";
            ss << "    \"angularDamping\": " << node.physics.angularDamping << ",\n";
            ss << "    \"keepUpright\": " << (node.physics.keepUpright ? "true" : "false") << ",\n";
            ss << "    \"allowSleeping\": " << (node.physics.allowSleeping ? "true" : "false") << ",\n";
            ss << "    \"gravityFactor\": " << node.physics.gravityFactor << ",\n";
            ss << "    \"motionQuality\": \"" << (node.physics.motionQuality == PhysicsMotionQuality::Precise ? "Precise" : "Normal") << "\",\n";
            ss << "    \"maxLinearVelocity\": " << node.physics.maxLinearVelocity << ",\n";
            ss << "    \"maxAngularVelocity\": " << node.physics.maxAngularVelocity << "\n";
            ss << "  }";

            if (node.kind == SceneNodeKind::PointLight)
            {
                ss << ",\n  \"light\": {\n";
                ss << "    \"color\": [" << node.light.color[0] << ", " << node.light.color[1] << ", " << node.light.color[2] << "],\n";
                ss << "    \"intensity\": " << node.light.intensity << ",\n";
                ss << "    \"range\": " << node.light.range << ",\n";
                ss << "    \"sourceRadius\": " << node.light.sourceRadius << ",\n";
                ss << "    \"falloff\": " << node.light.falloff << "\n";
                ss << "  }";
            }
            if (node.kind == SceneNodeKind::SkyAtmosphere)
            {
                ss << ",\n  \"skyAtmosphere\": {\n";
                ss << "    \"horizonColor\": [" << node.sky.horizonColor[0] << ", " << node.sky.horizonColor[1] << ", " << node.sky.horizonColor[2] << "],\n";
                ss << "    \"groundColor\": [" << node.sky.groundColor[0] << ", " << node.sky.groundColor[1] << ", " << node.sky.groundColor[2] << "],\n";
                ss << "    \"density\": " << node.sky.density << ",\n";
                ss << "    \"haze\": " << node.sky.haze << ",\n";
                ss << "    \"sunsetStrength\": " << node.sky.sunsetStrength << ",\n";
                ss << "    \"nightStrength\": " << node.sky.nightStrength << ",\n";
                ss << "    \"sunTintStrength\": " << node.sky.sunTintStrength << "\n";
                ss << "  }";
            }
            if (node.kind == SceneNodeKind::DirectionalLight)
            {
                ss << ",\n  \"directionalLight\": {\n";
                ss << "    \"color\": [" << node.directionalLight.color[0] << ", " << node.directionalLight.color[1] << ", " << node.directionalLight.color[2] << "],\n";
                ss << "    \"intensity\": " << node.directionalLight.intensity << ",\n";
                ss << "    \"specularSoftness\": " << node.directionalLight.specularSoftness << ",\n";
                ss << "    \"sunIntensity\": " << node.directionalLight.sunIntensity << ",\n";
                ss << "    \"sunSize\": " << node.directionalLight.sunSize << "\n";
                ss << "  }";
            }
            if (node.kind == SceneNodeKind::SkyLight)
            {
                ss << ",\n  \"skyLight\": {\n";
                ss << "    \"color\": [" << node.skyLight.color[0] << ", " << node.skyLight.color[1] << ", " << node.skyLight.color[2] << "],\n";
                ss << "    \"intensity\": " << node.skyLight.intensity << ",\n";
                ss << "    \"groundColor\": [" << node.skyLight.groundColor[0] << ", " << node.skyLight.groundColor[1] << ", " << node.skyLight.groundColor[2] << "]\n";
                ss << "  }";
            }
            if (node.kind == SceneNodeKind::PostProcessVolume)
            {
                ss << ",\n  \"postProcess\": {\n";
                ss << "    \"unbound\": " << (node.postProcessVolume.unbound ? "true" : "false") << ",\n";
                ss << "    \"priority\": " << node.postProcessVolume.priority << ",\n";
                ss << "    \"blendRadius\": " << node.postProcessVolume.blendRadius << ",\n";
                ss << "    \"weight\": " << node.postProcessVolume.weight << ",\n";
                ss << "    \"exposure\": " << node.postProcessVolume.exposure << ",\n";
                ss << "    \"temperature\": " << node.postProcessVolume.temperature << ",\n";
                ss << "    \"tint\": " << node.postProcessVolume.tint << ",\n";
                ss << "    \"contrast\": " << node.postProcessVolume.contrast << ",\n";
                ss << "    \"saturation\": " << node.postProcessVolume.saturation << ",\n";
                ss << "    \"shadows\": " << node.postProcessVolume.shadows << ",\n";
                ss << "    \"highlight\": " << node.postProcessVolume.highlight << ",\n";
                ss << "    \"brightness\": " << node.postProcessVolume.brightness << "\n";
                ss << "  }";
            }

            ss << "\n}";
            return ss.str();
        }

        std::string DumpSceneNodeJsonByGameObjectId(GameObjectId id) const
        {
            const int index = FindSceneNodeByGameObjectId(id);
            return index >= 0 ? DumpSceneNodeJson(index) : "{}";
        }

        std::string DumpSceneHierarchyJson(bool includeComponents = true) const
        {
            std::ostringstream ss;
            ss << "{\n";
            ss << "  \"levelPath\": \"" << EscapeJsonString(currentLevelPath_.generic_string()) << "\",\n";
            ss << "  \"simulationStatus\": \"" << SimulationStatusLabel() << "\",\n";
            ss << "  \"nodeCount\": " << SceneNodeCount(sceneRegistry_) << ",\n";
            ss << "  \"nodes\": [\n";

            bool firstNode = true;
            ForEachSceneNode(sceneRegistry_, [&](const entt::entity, const SceneNodeState& node, const int index)
                {
                    if (!firstNode)
                    {
                        ss << ",\n";
                    }
                    firstNode = false;

                    if (includeComponents)
                    {
                        ss << DumpSceneNodeJson(index);
                    }
                    else
                    {
                        ss << "    {\n";
                        ss << "      \"index\": " << index << ",\n";
                        ss << "      \"gameObjectId\": " << node.gameObjectId << ",\n";
                        ss << "      \"name\": \"" << EscapeJsonString(node.name) << "\",\n";
                        ss << "      \"kind\": \"" << SceneNodeKindToString(node.kind) << "\",\n";
                        ss << "      \"mobility\": \"" << (node.mobility == NodeMobility::Movable ? "Movable" : "Static") << "\",\n";
                        ss << "      \"assetPath\": \"" << EscapeJsonString(node.assetPath) << "\"\n";
                        ss << "    }";
                    }
                });

            ss << "\n  ]\n}";
            return ss.str();
        }

        std::string DumpSceneSummaryJson() const
        {
            int totalNodes = 0;
            int meshNodes = 0;
            int lightNodes = 0;
            int physicsNodes = 0;
            const Bounds3f sceneBounds = ComputeSceneBoundingBox();

            ForEachSceneNode(sceneRegistry_, [&](const entt::entity, const SceneNodeState& node, const int index)
                {
                    ++totalNodes;
                    if (node.kind == SceneNodeKind::StaticMesh || node.kind == SceneNodeKind::StaticBox)
                    {
                        ++meshNodes;
                    }
                    if (node.kind == SceneNodeKind::DirectionalLight || node.kind == SceneNodeKind::PointLight || node.kind == SceneNodeKind::SkyLight)
                    {
                        ++lightNodes;
                    }
                    if (node.physics.simulate)
                    {
                        ++physicsNodes;
                    }
                });

            std::ostringstream ss;
            ss << std::fixed << std::setprecision(3);
            ss << "{\n";
            ss << "  \"project\": \"" << EscapeJsonString(currentProject_.Info().name) << "\",\n";
            ss << "  \"currentLevel\": \"" << EscapeJsonString(currentLevelPath_.generic_string()) << "\",\n";
            ss << "  \"simulationStatus\": \"" << SimulationStatusLabel() << "\",\n";
            ss << "  \"totalNodes\": " << totalNodes << ",\n";
            ss << "  \"meshNodes\": " << meshNodes << ",\n";
            ss << "  \"lightNodes\": " << lightNodes << ",\n";
            ss << "  \"simulatedPhysicsBodies\": " << physicsNodes << ",\n";
            ss << "  \"bounds\": {\n";
            ss << "    \"valid\": " << (sceneBounds.valid ? "true" : "false") << ",\n";
            ss << "    \"min\": [" << (sceneBounds.valid ? sceneBounds.min.x : 0.0f) << ", " << (sceneBounds.valid ? sceneBounds.min.y : 0.0f) << ", " << (sceneBounds.valid ? sceneBounds.min.z : 0.0f) << "],\n";
            ss << "    \"max\": [" << (sceneBounds.valid ? sceneBounds.max.x : 0.0f) << ", " << (sceneBounds.valid ? sceneBounds.max.y : 0.0f) << ", " << (sceneBounds.valid ? sceneBounds.max.z : 0.0f) << "]\n";
            ss << "  }\n";
            ss << "}";
            return ss.str();
        }

        std::string GetProjectSummaryJson() const
        {
            std::ostringstream ss;
            ss << "{\n";
            ss << "  \"valid\": " << (currentProject_.IsValid() ? "true" : "false") << ",\n";
            ss << "  \"name\": \"" << EscapeJsonString(currentProject_.Info().name) << "\",\n";
            ss << "  \"rootPath\": \"" << EscapeJsonString(currentProject_.RootPath().generic_string()) << "\",\n";
            ss << "  \"contentPath\": \"" << EscapeJsonString(currentProject_.ContentPath().generic_string()) << "\",\n";
            ss << "  \"scenesPath\": \"" << EscapeJsonString(currentProject_.ScenesPath().generic_string()) << "\",\n";
            ss << "  \"startupScenePath\": \"" << EscapeJsonString(currentProject_.StartupScenePath().generic_string()) << "\",\n";
            ss << "  \"currentLevelPath\": \"" << EscapeJsonString(currentLevelPath_.generic_string()) << "\"\n";
            ss << "}";
            return ss.str();
        }

        std::string GetProjectSettingsJson() const
        {
            std::ostringstream ss;
            ss << std::fixed << std::setprecision(3);
            ss << "{\n";
            ss << "  \"editorScale\": " << projectSettings_.editorScale << ",\n";
            ss << "  \"vsyncEnabled\": " << (projectSettings_.vsyncEnabled ? "true" : "false") << ",\n";
            ss << "  \"frameLimit\": \"" << FrameLimitLabel(projectSettings_.frameLimit) << "\",\n";
            ss << "  \"textureQuality\": \"" << TextureQualityLabel(projectSettings_.textureQuality) << "\",\n";
            ss << "  \"antiAliasing\": \"" << AntiAliasingModeLabel(projectSettings_.antiAliasingMode) << "\",\n";
            ss << "  \"smaaThreshold\": " << projectSettings_.smaaThreshold << ",\n";
            ss << "  \"tonemapOperator\": \"" << TonemapOperatorLabel(projectSettings_.tonemapOperator) << "\",\n";
            ss << "  \"tonemapReinhardWhitePoint\": " << projectSettings_.tonemapReinhardWhitePoint << ",\n";
            ss << "  \"tonemapAcesStrength\": " << projectSettings_.tonemapAcesStrength << ",\n";
            ss << "  \"tonemapAcesShoulder\": " << projectSettings_.tonemapAcesShoulder << "\n";
            ss << "}";
            return ss.str();
        }

        // --------------------------------------------------------------------
        // Section 5: Universal Key-Path Reflection (Get & Set by String Path)
        // --------------------------------------------------------------------

        std::string DumpSceneNodeMarkdown(int index) const
        {
            if (!IsValidSceneNodeIndex(index))
            {
                return "";
            }

            const entt::entity entity = SceneNodeEntityAtIndex(sceneRegistry_, index);
            if (entity == entt::null)
            {
                return "";
            }

            const SceneNodeState* nodePtr = sceneRegistry_.try_get<const SceneNodeState>(entity);
            if (nodePtr == nullptr)
            {
                return "";
            }

            const SceneNodeState& node = *nodePtr;
            std::ostringstream ss;
            ss << std::fixed << std::setprecision(3);
            ss << "### [" << index << "] " << node.name << " (" << SceneNodeKindToString(node.kind) << ")\n";
            ss << "- **GameObjectId**: `" << node.gameObjectId << "`\n";
            ss << "- **Mobility**: " << (node.mobility == NodeMobility::Movable ? "Movable" : "Static") << "\n";
            if (!node.assetPath.empty())
            {
                ss << "- **Asset Path**: `" << node.assetPath << "`\n";
            }
            ss << "- **Transform**:\n";
            ss << "  - Position: `[" << node.transform.position[0] << ", " << node.transform.position[1] << ", " << node.transform.position[2] << "]`\n";
            ss << "  - Rotation: `[" << node.transform.rotation[0] << ", " << node.transform.rotation[1] << ", " << node.transform.rotation[2] << "]` (deg)\n";
            ss << "  - Scale: `[" << node.transform.scale[0] << ", " << node.transform.scale[1] << ", " << node.transform.scale[2] << "]`\n";

            if (node.kind == SceneNodeKind::StaticMesh || node.kind == SceneNodeKind::StaticBox || node.kind == SceneNodeKind::PhysicsFloor)
            {
                ss << "- **Material**:\n";
                ss << "  - Shader: `" << (node.material.shaderPath.empty() ? "Default" : node.material.shaderPath) << "`\n";
                ss << "  - Base Color Tint: `[" << node.material.baseColorTint[0] << ", " << node.material.baseColorTint[1] << ", " << node.material.baseColorTint[2] << "]`\n";
                ss << "  - Roughness: `" << node.material.roughnessFactor << "` | Metallic: `" << node.material.metallicFactor << "` | Specular: `" << node.material.specularFactor << "`\n";
                if (!node.material.baseColorTexture.empty()) ss << "  - Base Color Tex: `" << node.material.baseColorTexture << "`\n";
                if (!node.material.normalTexture.empty()) ss << "  - Normal Tex: `" << node.material.normalTexture << "`\n";
            }

            if (node.physics.simulate || node.kind == SceneNodeKind::StaticMesh || node.kind == SceneNodeKind::StaticBox || node.kind == SceneNodeKind::PhysicsFloor)
            {
                ss << "- **Physics**:\n";
                ss << "  - Simulate: `" << (node.physics.simulate ? "true" : "false") << "`\n";
                ss << "  - Mass: `" << node.physics.mass << " kg` | Friction: `" << node.physics.friction << "` | Restitution (Bounce): `" << node.physics.restitution << "`\n";
                ss << "  - Damping: Linear=`" << node.physics.linearDamping << "` Angular=`" << node.physics.angularDamping << "`\n";
                ss << "  - Keep Upright: `" << (node.physics.keepUpright ? "true" : "false") << "` | Allow Sleeping: `" << (node.physics.allowSleeping ? "true" : "false") << "`\n";
            }

            if (node.kind == SceneNodeKind::PointLight)
            {
                ss << "- **Point Light**:\n";
                ss << "  - Color: `[" << node.light.color[0] << ", " << node.light.color[1] << ", " << node.light.color[2] << "]` | Intensity: `" << node.light.intensity << "` | Range: `" << node.light.range << "`\n";
            }
            if (node.kind == SceneNodeKind::SkyAtmosphere)
            {
                ss << "- **Sky Atmosphere**:\n";
                ss << "  - Horizon Color: `[" << node.sky.horizonColor[0] << ", " << node.sky.horizonColor[1] << ", " << node.sky.horizonColor[2] << "]`\n";
                ss << "  - Ground Color: `[" << node.sky.groundColor[0] << ", " << node.sky.groundColor[1] << ", " << node.sky.groundColor[2] << "]`\n";
                ss << "  - Density: `" << node.sky.density << "` | Haze: `" << node.sky.haze << "` | Sunset Strength: `" << node.sky.sunsetStrength << "`\n";
            }
            if (node.kind == SceneNodeKind::DirectionalLight)
            {
                ss << "- **Directional Light**:\n";
                ss << "  - Color: `[" << node.directionalLight.color[0] << ", " << node.directionalLight.color[1] << ", " << node.directionalLight.color[2] << "]` | Intensity: `" << node.directionalLight.intensity << "`\n";
                ss << "  - Specular Softness: `" << node.directionalLight.specularSoftness << "` | Sun Intensity: `" << node.directionalLight.sunIntensity << "`\n";
            }
            if (node.kind == SceneNodeKind::SkyLight)
            {
                ss << "- **Sky Light**:\n";
                ss << "  - Color: `[" << node.skyLight.color[0] << ", " << node.skyLight.color[1] << ", " << node.skyLight.color[2] << "]` | Intensity: `" << node.skyLight.intensity << "`\n";
            }
            if (node.kind == SceneNodeKind::PostProcessVolume)
            {
                ss << "- **Post Process**:\n";
                ss << "  - Exposure: `" << node.postProcessVolume.exposure << "` | Brightness: `" << node.postProcessVolume.brightness << "` | Saturation: `" << node.postProcessVolume.saturation << "`\n";
                ss << "  - Gamma: `" << node.postProcessVolume.gamma << "` | Highlight: `" << node.postProcessVolume.highlight << "` | Contrast: `" << node.postProcessVolume.contrast << "`\n";
            }

            return ss.str();
        }

        std::string DumpSceneHierarchyMarkdown(bool includeDetails = true) const
        {
            std::ostringstream ss;
            ss << std::fixed << std::setprecision(2);
            ss << "# Scene Hierarchy: `" << currentLevelPath_.filename().generic_string() << "`\n\n";
            ss << "- **Simulation State**: `" << SimulationStatusLabel() << "`\n";
            ss << "- **Total Scene Entities**: `" << SceneNodeCount(sceneRegistry_) << "`\n\n";

            ss << "| Index | ID | Name | Kind | Mobility | Position | Rotation | Scale | Color Tint | Sim |\n";
            ss << "|---|---|---|---|---|---|---|---|---|---|\n";

            ForEachSceneNode(sceneRegistry_, [&](const entt::entity, const SceneNodeState& node, const int index)
                {
                    ss << "| " << index
                       << " | " << node.gameObjectId
                       << " | " << node.name
                       << " | " << SceneNodeKindToString(node.kind)
                       << " | " << (node.mobility == NodeMobility::Movable ? "Movable" : "Static")
                       << " | " << node.transform.position[0] << ", " << node.transform.position[1] << ", " << node.transform.position[2]
                       << " | " << node.transform.rotation[0] << ", " << node.transform.rotation[1] << ", " << node.transform.rotation[2]
                       << " | " << node.transform.scale[0] << ", " << node.transform.scale[1] << ", " << node.transform.scale[2]
                       << " | " << node.material.baseColorTint[0] << ", " << node.material.baseColorTint[1] << ", " << node.material.baseColorTint[2]
                       << " | " << (node.physics.simulate ? "Yes" : "No")
                       << " |\n";
                });

            if (includeDetails)
            {
                ss << "\n## Node Details\n\n";
                ForEachSceneNode(sceneRegistry_, [&](const entt::entity, const SceneNodeState&, const int index)
                    {
                        ss << DumpSceneNodeMarkdown(index) << "\n";
                    });
            }

            return ss.str();
        }

        std::string DumpSceneSummaryMarkdown() const
        {
            int totalNodes = 0;
            int meshNodes = 0;
            int lightNodes = 0;
            int physicsNodes = 0;
            const Bounds3f sceneBounds = ComputeSceneBoundingBox();

            ForEachSceneNode(sceneRegistry_, [&](const entt::entity, const SceneNodeState& node, const int index)
                {
                    ++totalNodes;
                    if (node.kind == SceneNodeKind::StaticMesh || node.kind == SceneNodeKind::StaticBox)
                    {
                        ++meshNodes;
                    }
                    if (node.kind == SceneNodeKind::DirectionalLight || node.kind == SceneNodeKind::PointLight || node.kind == SceneNodeKind::SkyLight)
                    {
                        ++lightNodes;
                    }
                    if (node.physics.simulate)
                    {
                        ++physicsNodes;
                    }
                });

            std::ostringstream ss;
            ss << std::fixed << std::setprecision(3);
            ss << "## Level Summary: `" << currentLevelPath_.filename().generic_string() << "`\n\n";
            ss << "| Metric | Value |\n";
            ss << "|---|---|\n";
            ss << "| **Project** | `" << currentProject_.Info().name << "` |\n";
            ss << "| **Level File** | `" << currentLevelPath_.generic_string() << "` |\n";
            ss << "| **Simulation Status** | `" << SimulationStatusLabel() << "` |\n";
            ss << "| **Total Nodes** | `" << totalNodes << "` |\n";
            ss << "| **Mesh / Geometry Nodes** | `" << meshNodes << "` |\n";
            ss << "| **Light Entities** | `" << lightNodes << "` |\n";
            ss << "| **Active Rigid Bodies** | `" << physicsNodes << "` |\n";
            if (sceneBounds.valid)
            {
                ss << "| **World Bounds Min** | `[" << sceneBounds.min.x << ", " << sceneBounds.min.y << ", " << sceneBounds.min.z << "]` |\n";
                ss << "| **World Bounds Max** | `[" << sceneBounds.max.x << ", " << sceneBounds.max.y << ", " << sceneBounds.max.z << "]` |\n";
            }
            return ss.str();
        }

        std::string GetProjectSummaryMarkdown() const
        {
            std::ostringstream ss;
            ss << "## Project Overview: `" << currentProject_.Info().name << "`\n\n";
            ss << "| Property | Path / Value |\n";
            ss << "|---|---|\n";
            ss << "| **Project Name** | `" << currentProject_.Info().name << "` |\n";
            ss << "| **Root Directory** | `" << currentProject_.RootPath().generic_string() << "` |\n";
            ss << "| **Content Folder** | `" << currentProject_.ContentPath().generic_string() << "` |\n";
            ss << "| **Scenes Folder** | `" << currentProject_.ScenesPath().generic_string() << "` |\n";
            ss << "| **Startup Level** | `" << currentProject_.StartupScenePath().generic_string() << "` |\n";
            ss << "| **Active Level** | `" << currentLevelPath_.generic_string() << "` |\n";
            return ss.str();
        }

        std::string DumpEngineStatsMarkdown() const
        {
            const auto& gpuTimings = renderer_.GpuTimings();
            const auto& instancingStats = renderer_.CurrentInstancingStats();
            const auto& physicsStats = physics_.GetFrameStats();
            const float fps = smoothedFrameMs_ > 0.0001f ? (1000.0f / smoothedFrameMs_) : 0.0f;

            std::ostringstream ss;
            ss << std::fixed << std::setprecision(2);
            ss << "### Realtime Engine Statistics\n\n";
            ss << "| Metric | Value |\n";
            ss << "|---|---|\n";
            ss << "| **Frame Rate** | `" << fps << " FPS` (`" << smoothedFrameMs_ << " ms`) |\n";
            ss << "| **Simulation State** | `" << SimulationStatusLabel() << "` |\n";
            ss << "| **Physics Step** | `" << physicsStats.stepMilliseconds << " ms` (" << physicsStats.substeps << " substeps, " << physicsStats.bodyCount << " bodies) |\n";
            ss << "| **CPU Total** | `" << statsSnapshot_.cpuTotalMs << " ms` |\n";
            ss << "| **CPU Physics** | `" << statsSnapshot_.cpuPhysicsMs << " ms` |\n";
            ss << "| **CPU Scene & Tasks** | `" << statsSnapshot_.cpuTasksMs << " ms` |\n";
            ss << "| **CPU UI & Draw Prep** | `" << statsSnapshot_.cpuUiMs << " ms` |\n";
            ss << "| **CPU Render Submit** | `" << statsSnapshot_.cpuRenderSubmitMs << " ms` |\n";
            ss << "| **CPU Wait / Present** | `" << statsSnapshot_.cpuWaitMs << " ms` |\n";
            ss << "| **Total Scene Entities** | `" << SceneNodeCount(sceneRegistry_) << "` |\n";
            ss << "| **GPU Render Span** | `" << (gpuTimings.valid ? gpuTimings.frameMilliseconds : 0.0f) << " ms` |\n";
            ss << "| **GPU Culling Mode** | `" << (instancingStats.gpuCullingActive ? (instancingStats.occlusionCullingActive ? "Frustum + Current-Frame Hi-Z Occlusion" : "Frustum Only") : "Disabled") << "` |\n";
            ss << "| **Visible / Culled Instances** | `" << instancingStats.visibleInstances << " visible / " << instancingStats.culledInstances << " culled` |\n";
            ss << "| **Instanced Batches** | `" << instancingStats.instancedBatches << " batches (" << instancingStats.instancedInstances << " instances)` |\n";

            if (gpuTimings.valid && !gpuTimings.passes.empty())
            {
                ss << "\n#### GPU Pass Timings\n\n";
                ss << "| Pass Name | Duration (ms) |\n";
                ss << "|---|---|\n";
                for (const auto& pass : gpuTimings.passes)
                {
                    ss << "| `" << pass.name << "` | `" << pass.milliseconds << " ms` |\n";
                }
            }
            return ss.str();
        }

        std::string DumpEngineStatsJson() const
        {
            const auto& gpuTimings = renderer_.GpuTimings();
            const auto& instancingStats = renderer_.CurrentInstancingStats();
            const auto& physicsStats = physics_.GetFrameStats();
            const float fps = smoothedFrameMs_ > 0.0001f ? (1000.0f / smoothedFrameMs_) : 0.0f;

            std::ostringstream ss;
            ss << std::fixed << std::setprecision(3);
            ss << "{\n";
            ss << "  \"fps\": " << fps << ",\n";
            ss << "  \"frameMs\": " << smoothedFrameMs_ << ",\n";
            ss << "  \"cpu\": {\n";
            ss << "    \"totalMs\": " << statsSnapshot_.cpuTotalMs << ",\n";
            ss << "    \"physicsMs\": " << statsSnapshot_.cpuPhysicsMs << ",\n";
            ss << "    \"tasksMs\": " << statsSnapshot_.cpuTasksMs << ",\n";
            ss << "    \"uiMs\": " << statsSnapshot_.cpuUiMs << ",\n";
            ss << "    \"submitMs\": " << statsSnapshot_.cpuRenderSubmitMs << ",\n";
            ss << "    \"waitMs\": " << statsSnapshot_.cpuWaitMs << "\n";
            ss << "  },\n";
            ss << "  \"simulation\": {\n";
            ss << "    \"status\": \"" << SimulationStatusLabel() << "\",\n";
            ss << "    \"active\": " << (physicsStats.active ? "true" : "false") << ",\n";
            ss << "    \"stepMs\": " << physicsStats.stepMilliseconds << ",\n";
            ss << "    \"bodyCount\": " << physicsStats.bodyCount << ",\n";
            ss << "    \"substeps\": " << physicsStats.substeps << "\n";
            ss << "  },\n";
            ss << "  \"culling\": {\n";
            ss << "    \"active\": " << (instancingStats.gpuCullingActive ? "true" : "false") << ",\n";
            ss << "    \"occlusionActive\": " << (instancingStats.occlusionCullingActive ? "true" : "false") << ",\n";
            ss << "    \"sourceInstances\": " << instancingStats.sourceInstances << ",\n";
            ss << "    \"visibleInstances\": " << instancingStats.visibleInstances << ",\n";
            ss << "    \"culledInstances\": " << instancingStats.culledInstances << ",\n";
            ss << "    \"batches\": " << instancingStats.batches << ",\n";
            ss << "    \"instancedBatches\": " << instancingStats.instancedBatches << ",\n";
            ss << "    \"instancedInstances\": " << instancingStats.instancedInstances << ",\n";
            ss << "    \"maxInstancesPerBatch\": " << instancingStats.maxInstancesPerBatch << "\n";
            ss << "  },\n";
            ss << "  \"gpu\": {\n";
            ss << "    \"valid\": " << (gpuTimings.valid ? "true" : "false") << ",\n";
            ss << "    \"frameMs\": " << gpuTimings.frameMilliseconds << ",\n";
            ss << "    \"passes\": [\n";
            for (std::size_t i = 0; i < gpuTimings.passes.size(); ++i)
            {
                ss << "      { \"name\": \"" << EscapeJsonString(gpuTimings.passes[i].name) << "\", \"ms\": " << gpuTimings.passes[i].milliseconds << " }"
                   << (i + 1 < gpuTimings.passes.size() ? ",\n" : "\n");
            }
            ss << "    ]\n";
            ss << "  }\n";
            ss << "}";
            return ss.str();
        }

        std::string GetEngineStat(std::string_view propertyPath) const
        {
            const std::string pathLower = ToLowerAsciiCopy(std::string(propertyPath));
            const auto& gpuTimings = renderer_.GpuTimings();
            const auto& instancingStats = renderer_.CurrentInstancingStats();
            const auto& physicsStats = physics_.GetFrameStats();
            char buffer[64];

            if (pathLower == "fps")
            {
                const float fps = smoothedFrameMs_ > 0.0001f ? (1000.0f / smoothedFrameMs_) : 0.0f;
                std::snprintf(buffer, sizeof(buffer), "%.1f", fps);
                return buffer;
            }
            if (pathLower == "framems" || pathLower == "ms")
            {
                std::snprintf(buffer, sizeof(buffer), "%.2f", smoothedFrameMs_);
                return buffer;
            }
            if (pathLower == "physics.stepms" || pathLower == "physicsms")
            {
                std::snprintf(buffer, sizeof(buffer), "%.3f", physicsStats.stepMilliseconds);
                return buffer;
            }
            if (pathLower == "physics.bodies" || pathLower == "bodycount")
            {
                return std::to_string(physicsStats.bodyCount);
            }
            if (pathLower == "culling.visible" || pathLower == "visibleinstances")
            {
                return std::to_string(instancingStats.visibleInstances);
            }
            if (pathLower == "culling.culled" || pathLower == "culledinstances")
            {
                return std::to_string(instancingStats.culledInstances);
            }
            if (pathLower == "culling.sourceinstances" || pathLower == "sourceinstances")
            {
                return std::to_string(instancingStats.sourceInstances);
            }
            if (pathLower == "gpu.framems" || pathLower == "gpums")
            {
                std::snprintf(buffer, sizeof(buffer), "%.2f", gpuTimings.frameMilliseconds);
                return buffer;
            }
            return "";
        }

        std::string GetSceneNodeProperty(int index, std::string_view propertyPath) const
        {
            if (!IsValidSceneNodeIndex(index))
            {
                return "";
            }
            const entt::entity entity = SceneNodeEntityAtIndex(sceneRegistry_, index);
            if (entity == entt::null)
            {
                return "";
            }
            const SceneNodeState* nodePtr = sceneRegistry_.try_get<const SceneNodeState>(entity);
            if (nodePtr == nullptr)
            {
                return "";
            }

            const SceneNodeState& node = *nodePtr;
            const std::string pathLower = ToLowerAsciiCopy(std::string(propertyPath));
            char buffer[128];

            if (pathLower == "name") return node.name;
            if (pathLower == "kind") return SceneNodeKindToString(node.kind);
            if (pathLower == "mobility") return node.mobility == NodeMobility::Movable ? "Movable" : "Static";
            if (pathLower == "assetpath" || pathLower == "asset") return node.assetPath;
            if (pathLower == "gameobjectid" || pathLower == "id") return std::to_string(node.gameObjectId);

            if (pathLower == "transform.position" || pathLower == "position" || pathLower == "pos" || pathLower == "transform.pos")
            {
                std::snprintf(buffer, sizeof(buffer), "%.4f,%.4f,%.4f", node.transform.position[0], node.transform.position[1], node.transform.position[2]);
                return buffer;
            }
            if (pathLower == "transform.rotation" || pathLower == "rotation" || pathLower == "rot" || pathLower == "transform.rot")
            {
                std::snprintf(buffer, sizeof(buffer), "%.4f,%.4f,%.4f", node.transform.rotation[0], node.transform.rotation[1], node.transform.rotation[2]);
                return buffer;
            }
            if (pathLower == "transform.scale" || pathLower == "scale" || pathLower == "scl" || pathLower == "transform.scl")
            {
                std::snprintf(buffer, sizeof(buffer), "%.4f,%.4f,%.4f", node.transform.scale[0], node.transform.scale[1], node.transform.scale[2]);
                return buffer;
            }

            if (pathLower == "material.shaderpath" || pathLower == "shader") return node.material.shaderPath;
            if (pathLower == "material.basecolortint" || pathLower == "basecolortint" || pathLower == "color" || pathLower == "tint" || pathLower == "material.color" || pathLower == "material.tint")
            {
                std::snprintf(buffer, sizeof(buffer), "%.4f,%.4f,%.4f", node.material.baseColorTint[0], node.material.baseColorTint[1], node.material.baseColorTint[2]);
                return buffer;
            }
            if (pathLower == "material.roughnessfactor" || pathLower == "roughness" || pathLower == "material.roughness") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.material.roughnessFactor); return buffer; }
            if (pathLower == "material.metallicfactor" || pathLower == "metallic" || pathLower == "material.metallic") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.material.metallicFactor); return buffer; }
            if (pathLower == "material.specularfactor" || pathLower == "specular" || pathLower == "material.specular") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.material.specularFactor); return buffer; }
            if (pathLower == "material.brightness") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.material.brightness); return buffer; }
            if (pathLower == "material.saturation") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.material.saturation); return buffer; }
            if (pathLower == "material.normalstrength") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.material.normalStrength); return buffer; }
            if (pathLower == "material.basecolortexture") return node.material.baseColorTexture;
            if (pathLower == "material.normaltexture") return node.material.normalTexture;
            if (pathLower == "material.metallictexture") return node.material.metallicTexture;
            if (pathLower == "material.roughnesstexture") return node.material.roughnessTexture;
            if (pathLower == "material.speculartexture") return node.material.specularTexture;

            if (pathLower == "physics.simulate" || pathLower == "simulate" || pathLower == "simulated") return node.physics.simulate ? "true" : "false";
            if (pathLower == "physics.mass" || pathLower == "mass") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.physics.mass); return buffer; }
            if (pathLower == "physics.friction" || pathLower == "friction") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.physics.friction); return buffer; }
            if (pathLower == "physics.restitution" || pathLower == "restitution" || pathLower == "bounce" || pathLower == "physics.bounce") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.physics.restitution); return buffer; }
            if (pathLower == "physics.lineardamping") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.physics.linearDamping); return buffer; }
            if (pathLower == "physics.angulardamping") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.physics.angularDamping); return buffer; }
            if (pathLower == "physics.keepupright") return node.physics.keepUpright ? "true" : "false";
            if (pathLower == "physics.allowsleeping") return node.physics.allowSleeping ? "true" : "false";
            if (pathLower == "physics.gravityfactor" || pathLower == "gravity" || pathLower == "physics.gravity") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.physics.gravityFactor); return buffer; }

            if (pathLower == "light.color")
            {
                std::snprintf(buffer, sizeof(buffer), "%.4f,%.4f,%.4f", node.light.color[0], node.light.color[1], node.light.color[2]);
                return buffer;
            }
            if (pathLower == "light.intensity") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.light.intensity); return buffer; }
            if (pathLower == "light.range") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.light.range); return buffer; }
            if (pathLower == "light.sourceradius") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.light.sourceRadius); return buffer; }
            if (pathLower == "light.falloff") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.light.falloff); return buffer; }

            if (pathLower == "sky.horizoncolor" || pathLower == "skyatmosphere.horizoncolor")
            {
                std::snprintf(buffer, sizeof(buffer), "%.4f,%.4f,%.4f", node.sky.horizonColor[0], node.sky.horizonColor[1], node.sky.horizonColor[2]);
                return buffer;
            }
            if (pathLower == "sky.groundcolor" || pathLower == "skyatmosphere.groundcolor")
            {
                std::snprintf(buffer, sizeof(buffer), "%.4f,%.4f,%.4f", node.sky.groundColor[0], node.sky.groundColor[1], node.sky.groundColor[2]);
                return buffer;
            }
            if (pathLower == "sky.density" || pathLower == "skyatmosphere.density") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.sky.density); return buffer; }
            if (pathLower == "sky.haze" || pathLower == "skyatmosphere.haze") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.sky.haze); return buffer; }
            if (pathLower == "sky.sunsetstrength" || pathLower == "skyatmosphere.sunsetstrength") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.sky.sunsetStrength); return buffer; }
            if (pathLower == "sky.nightstrength" || pathLower == "skyatmosphere.nightstrength") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.sky.nightStrength); return buffer; }
            if (pathLower == "sky.suntintstrength" || pathLower == "skyatmosphere.suntintstrength") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.sky.sunTintStrength); return buffer; }

            if (pathLower == "directionallight.color")
            {
                std::snprintf(buffer, sizeof(buffer), "%.4f,%.4f,%.4f", node.directionalLight.color[0], node.directionalLight.color[1], node.directionalLight.color[2]);
                return buffer;
            }
            if (pathLower == "directionallight.intensity") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.directionalLight.intensity); return buffer; }
            if (pathLower == "directionallight.specularsoftness") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.directionalLight.specularSoftness); return buffer; }
            if (pathLower == "directionallight.sunintensity") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.directionalLight.sunIntensity); return buffer; }
            if (pathLower == "directionallight.sunsize") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.directionalLight.sunSize); return buffer; }

            if (pathLower == "skylight.color")
            {
                std::snprintf(buffer, sizeof(buffer), "%.4f,%.4f,%.4f", node.skyLight.color[0], node.skyLight.color[1], node.skyLight.color[2]);
                return buffer;
            }
            if (pathLower == "skylight.intensity") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.skyLight.intensity); return buffer; }
            if (pathLower == "skylight.groundcolor")
            {
                std::snprintf(buffer, sizeof(buffer), "%.4f,%.4f,%.4f", node.skyLight.groundColor[0], node.skyLight.groundColor[1], node.skyLight.groundColor[2]);
                return buffer;
            }

            if (pathLower == "postprocess.exposure" || pathLower == "exposure") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.postProcessVolume.exposure); return buffer; }
            if (pathLower == "postprocess.temperature" || pathLower == "temperature") { std::snprintf(buffer, sizeof(buffer), "%.1f", node.postProcessVolume.temperature); return buffer; }
            if (pathLower == "postprocess.tint" || pathLower == "tint") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.postProcessVolume.tint); return buffer; }
            if (pathLower == "postprocess.contrast" || pathLower == "contrast") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.postProcessVolume.contrast); return buffer; }
            if (pathLower == "postprocess.saturation" || pathLower == "saturation") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.postProcessVolume.saturation); return buffer; }
            if (pathLower == "postprocess.shadows" || pathLower == "shadows") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.postProcessVolume.shadows); return buffer; }
            if (pathLower == "postprocess.highlight" || pathLower == "highlight") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.postProcessVolume.highlight); return buffer; }
            if (pathLower == "postprocess.brightness") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.postProcessVolume.brightness); return buffer; }
            if (pathLower == "postprocess.blendradius" || pathLower == "blendradius") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.postProcessVolume.blendRadius); return buffer; }
            if (pathLower == "postprocess.weight" || pathLower == "weight") { std::snprintf(buffer, sizeof(buffer), "%.4f", node.postProcessVolume.weight); return buffer; }
            if (pathLower == "postprocess.priority" || pathLower == "priority") { std::snprintf(buffer, sizeof(buffer), "%d", node.postProcessVolume.priority); return buffer; }

            return "";
        }

        bool SetSceneNodeProperty(int index, std::string_view propertyPath, std::string_view valueString)
        {
            if (!IsValidSceneNodeIndex(index))
            {
                return false;
            }
            const entt::entity entity = SceneNodeEntityAtIndex(sceneRegistry_, index);
            if (entity == entt::null)
            {
                return false;
            }
            SceneNodeState* nodePtr = sceneRegistry_.try_get<SceneNodeState>(entity);
            if (nodePtr == nullptr)
            {
                return false;
            }

            BeginSceneEditTransaction();
            SceneNodeState& node = *nodePtr;
            const std::string pathLower = ToLowerAsciiCopy(std::string(propertyPath));
            const std::string valStr = std::string(valueString);
            const auto parseBool = [](std::string_view val) -> bool
            {
                const std::string low = ToLowerAsciiCopy(std::string(val));
                return low == "true" || low == "1" || low == "yes" || low == "on";
            };
            const auto parseFloat = [](const std::string& val, float fallback = 0.0f) -> float
            {
                try { return std::stof(val); } catch (...) { return fallback; }
            };

            bool changed = false;

            if (pathLower == "name") { node.name = valStr; changed = true; }
            else if (pathLower == "kind") { node.kind = StringToSceneNodeKind(valStr); changed = true; }
            else if (pathLower == "mobility") { node.mobility = parseBool(valStr) || ToLowerAsciiCopy(valStr) == "movable" ? NodeMobility::Movable : NodeMobility::Static; changed = true; }
            else if (pathLower == "assetpath" || pathLower == "asset") { node.assetPath = valStr; changed = true; }
            else if (pathLower == "transform.position" || pathLower == "position" || pathLower == "pos" || pathLower == "transform.pos")
            {
                ParseEditorStateScalars(valStr, "%f,%f,%f", &node.transform.position[0], &node.transform.position[1], &node.transform.position[2]);
                changed = true;
            }
            else if (pathLower == "transform.rotation" || pathLower == "rotation" || pathLower == "rot" || pathLower == "transform.rot")
            {
                ParseEditorStateScalars(valStr, "%f,%f,%f", &node.transform.rotation[0], &node.transform.rotation[1], &node.transform.rotation[2]);
                changed = true;
            }
            else if (pathLower == "transform.scale" || pathLower == "scale" || pathLower == "scl" || pathLower == "transform.scl")
            {
                ParseEditorStateScalars(valStr, "%f,%f,%f", &node.transform.scale[0], &node.transform.scale[1], &node.transform.scale[2]);
                changed = true;
            }
            else if (pathLower == "material.shaderpath" || pathLower == "shader") { node.material.shaderPath = valStr; changed = true; }
            else if (pathLower == "material.basecolortint" || pathLower == "basecolortint" || pathLower == "color" || pathLower == "tint" || pathLower == "material.color" || pathLower == "material.tint")
            {
                ParseEditorStateScalars(valStr, "%f,%f,%f", &node.material.baseColorTint[0], &node.material.baseColorTint[1], &node.material.baseColorTint[2]);
                changed = true;
            }
            else if (pathLower == "material.roughnessfactor" || pathLower == "roughness" || pathLower == "material.roughness") { node.material.roughnessFactor = parseFloat(valStr, 0.5f); changed = true; }
            else if (pathLower == "material.metallicfactor" || pathLower == "metallic" || pathLower == "material.metallic") { node.material.metallicFactor = parseFloat(valStr, 0.0f); changed = true; }
            else if (pathLower == "material.specularfactor" || pathLower == "specular" || pathLower == "material.specular") { node.material.specularFactor = parseFloat(valStr, 0.5f); changed = true; }
            else if (pathLower == "material.brightness") { node.material.brightness = parseFloat(valStr, 1.0f); changed = true; }
            else if (pathLower == "material.saturation") { node.material.saturation = parseFloat(valStr, 1.0f); changed = true; }
            else if (pathLower == "material.normalstrength") { node.material.normalStrength = parseFloat(valStr, 1.0f); changed = true; }
            else if (pathLower == "material.basecolortexture") { node.material.baseColorTexture = valStr; changed = true; }
            else if (pathLower == "material.normaltexture") { node.material.normalTexture = valStr; changed = true; }
            else if (pathLower == "material.metallictexture") { node.material.metallicTexture = valStr; changed = true; }
            else if (pathLower == "material.roughnesstexture") { node.material.roughnessTexture = valStr; changed = true; }
            else if (pathLower == "material.speculartexture") { node.material.specularTexture = valStr; changed = true; }
            else if (pathLower == "physics.simulate" || pathLower == "simulate" || pathLower == "simulated") { node.physics.simulate = parseBool(valStr); changed = true; }
            else if (pathLower == "physics.mass" || pathLower == "mass") { node.physics.mass = parseFloat(valStr, 1.0f); changed = true; }
            else if (pathLower == "physics.friction" || pathLower == "friction") { node.physics.friction = parseFloat(valStr, 0.45f); changed = true; }
            else if (pathLower == "physics.restitution" || pathLower == "restitution" || pathLower == "bounce" || pathLower == "physics.bounce") { node.physics.restitution = parseFloat(valStr, 0.05f); changed = true; }
            else if (pathLower == "physics.lineardamping") { node.physics.linearDamping = parseFloat(valStr, 0.05f); changed = true; }
            else if (pathLower == "physics.angulardamping") { node.physics.angularDamping = parseFloat(valStr, 0.05f); changed = true; }
            else if (pathLower == "physics.keepupright") { node.physics.keepUpright = parseBool(valStr); changed = true; }
            else if (pathLower == "physics.allowsleeping") { node.physics.allowSleeping = parseBool(valStr); changed = true; }
            else if (pathLower == "physics.gravityfactor" || pathLower == "gravity" || pathLower == "physics.gravity") { node.physics.gravityFactor = parseFloat(valStr, 1.0f); changed = true; }
            else if (pathLower == "light.color")
            {
                ParseEditorStateScalars(valStr, "%f,%f,%f", &node.light.color[0], &node.light.color[1], &node.light.color[2]);
                changed = true;
            }
            else if (pathLower == "light.intensity") { node.light.intensity = parseFloat(valStr, 4.0f); changed = true; }
            else if (pathLower == "light.range") { node.light.range = parseFloat(valStr, 8.0f); changed = true; }
            else if (pathLower == "light.sourceradius") { node.light.sourceRadius = parseFloat(valStr, 1.0f); changed = true; }
            else if (pathLower == "light.falloff") { node.light.falloff = parseFloat(valStr, 2.0f); changed = true; }
            else if (pathLower == "sky.horizoncolor" || pathLower == "skyatmosphere.horizoncolor")
            {
                ParseEditorStateScalars(valStr, "%f,%f,%f", &node.sky.horizonColor[0], &node.sky.horizonColor[1], &node.sky.horizonColor[2]);
                changed = true;
            }
            else if (pathLower == "sky.groundcolor" || pathLower == "skyatmosphere.groundcolor")
            {
                ParseEditorStateScalars(valStr, "%f,%f,%f", &node.sky.groundColor[0], &node.sky.groundColor[1], &node.sky.groundColor[2]);
                changed = true;
            }
            else if (pathLower == "sky.density" || pathLower == "skyatmosphere.density") { node.sky.density = parseFloat(valStr, 1.25f); changed = true; }
            else if (pathLower == "sky.haze" || pathLower == "skyatmosphere.haze") { node.sky.haze = parseFloat(valStr, 0.35f); changed = true; }
            else if (pathLower == "sky.sunsetstrength" || pathLower == "skyatmosphere.sunsetstrength") { node.sky.sunsetStrength = parseFloat(valStr, 1.85f); changed = true; }
            else if (pathLower == "sky.nightstrength" || pathLower == "skyatmosphere.nightstrength") { node.sky.nightStrength = parseFloat(valStr, 1.40f); changed = true; }
            else if (pathLower == "sky.suntintstrength" || pathLower == "skyatmosphere.suntintstrength") { node.sky.sunTintStrength = parseFloat(valStr, 0.72f); changed = true; }
            else if (pathLower == "directionallight.color")
            {
                ParseEditorStateScalars(valStr, "%f,%f,%f", &node.directionalLight.color[0], &node.directionalLight.color[1], &node.directionalLight.color[2]);
                changed = true;
            }
            else if (pathLower == "directionallight.intensity") { node.directionalLight.intensity = parseFloat(valStr, 3.6f); changed = true; }
            else if (pathLower == "directionallight.specularsoftness") { node.directionalLight.specularSoftness = parseFloat(valStr, 0.55f); changed = true; }
            else if (pathLower == "directionallight.sunintensity") { node.directionalLight.sunIntensity = parseFloat(valStr, 1.0f); changed = true; }
            else if (pathLower == "directionallight.sunsize") { node.directionalLight.sunSize = parseFloat(valStr, 0.085f); changed = true; }
            else if (pathLower == "skylight.color")
            {
                ParseEditorStateScalars(valStr, "%f,%f,%f", &node.skyLight.color[0], &node.skyLight.color[1], &node.skyLight.color[2]);
                changed = true;
            }
            else if (pathLower == "skylight.intensity") { node.skyLight.intensity = parseFloat(valStr, 0.5f); changed = true; }
            else if (pathLower == "skylight.groundcolor")
            {
                ParseEditorStateScalars(valStr, "%f,%f,%f", &node.skyLight.groundColor[0], &node.skyLight.groundColor[1], &node.skyLight.groundColor[2]);
                changed = true;
            }
            else if (pathLower == "postprocess.exposure" || pathLower == "exposure") { node.postProcessVolume.exposure = parseFloat(valStr, 0.0f); changed = true; }
            else if (pathLower == "postprocess.temperature" || pathLower == "temperature") { node.postProcessVolume.temperature = parseFloat(valStr, 6500.0f); changed = true; }
            else if (pathLower == "postprocess.tint" || pathLower == "tint") { node.postProcessVolume.tint = parseFloat(valStr, 0.0f); changed = true; }
            else if (pathLower == "postprocess.contrast" || pathLower == "contrast") { node.postProcessVolume.contrast = parseFloat(valStr, 1.0f); changed = true; }
            else if (pathLower == "postprocess.saturation" || pathLower == "saturation") { node.postProcessVolume.saturation = parseFloat(valStr, 1.0f); changed = true; }
            else if (pathLower == "postprocess.shadows" || pathLower == "shadows") { node.postProcessVolume.shadows = parseFloat(valStr, 1.0f); changed = true; }
            else if (pathLower == "postprocess.highlight" || pathLower == "highlight") { node.postProcessVolume.highlight = parseFloat(valStr, 1.0f); changed = true; }
            else if (pathLower == "postprocess.brightness") { node.postProcessVolume.brightness = parseFloat(valStr, 1.0f); changed = true; }
            else if (pathLower == "postprocess.blendradius" || pathLower == "blendradius") { node.postProcessVolume.blendRadius = parseFloat(valStr, 1.0f); changed = true; }
            else if (pathLower == "postprocess.weight" || pathLower == "weight") { node.postProcessVolume.weight = parseFloat(valStr, 1.0f); changed = true; }
            else if (pathLower == "postprocess.priority" || pathLower == "priority") { try { node.postProcessVolume.priority = std::stoi(valStr); changed = true; } catch (...) {} }
            else if (pathLower == "postprocess.unbound") { node.postProcessVolume.unbound = parseBool(valStr); changed = true; }

            if (changed)
            {
                SanitizeSceneNodeState(node);
                if (viewportMode_ == ViewportMode::Play && IsPhysicsConfigurableNodeKind(node.kind) && node.physics.simulate)
                {
                    physics_.ApplySceneBodyPhysics(entity, node.physics);
                    physics_.SetSceneBodyTransform(entity, node.transform);
                }
                MarkProjectDirty();
            }

            return changed;
        }

        bool SetProjectSettingValue(std::string_view propertyPath, std::string_view valueString)
        {
            const std::string pathLower = ToLowerAsciiCopy(std::string(propertyPath));
            const std::string valStr = std::string(valueString);
            const auto parseBool = [](std::string_view val) -> bool
            {
                const std::string low = ToLowerAsciiCopy(std::string(val));
                return low == "true" || low == "1" || low == "yes" || low == "on";
            };
            const auto parseFloat = [](const std::string& val, float fallback = 0.0f) -> float
            {
                try { return std::stof(val); } catch (...) { return fallback; }
            };

            bool changed = false;

            if (pathLower == "vsync" || pathLower == "vsyncenabled") { projectSettings_.vsyncEnabled = parseBool(valStr); changed = true; }
            else if (pathLower == "editorscale" || pathLower == "scale") { projectSettings_.editorScale = std::clamp(parseFloat(valStr, 0.9f), 0.5f, 3.0f); changed = true; }
            else if (pathLower == "smathreshold" || pathLower == "antialiasingthreshold") { projectSettings_.smaaThreshold = std::clamp(parseFloat(valStr, 0.1f), 0.01f, 0.5f); changed = true; }
            else if (pathLower == "tonemapreinhardwhitepoint") { projectSettings_.tonemapReinhardWhitePoint = std::clamp(parseFloat(valStr, 4.0f), 0.001f, 256.0f); changed = true; }
            else if (pathLower == "tonemapexposurebias" || pathLower == "exposurebias") { projectSettings_.tonemapExposureBias = std::clamp(parseFloat(valStr, 0.0f), -16.0f, 16.0f); changed = true; }
            else if (pathLower == "tonemapoutputgamma" || pathLower == "outputgamma") { projectSettings_.tonemapOutputGamma = std::clamp(parseFloat(valStr, 2.2f), 0.1f, 5.0f); changed = true; }
            else if (pathLower == "tonemapdither" || pathLower == "dither") { projectSettings_.tonemapDither = parseBool(valStr); changed = true; }
            else if (pathLower == "tonemapautoexposure" || pathLower == "autoexposure") { projectSettings_.tonemapAutoExposure = parseBool(valStr); changed = true; }
            else if (pathLower == "tonemapautoexposureminev" || pathLower == "autoexposureminev") { projectSettings_.tonemapAutoExposureMinEv = std::clamp(parseFloat(valStr, -8.0f), -16.0f, 0.0f); changed = true; }
            else if (pathLower == "tonemapautoexposuremaxev" || pathLower == "autoexposuremaxev") { projectSettings_.tonemapAutoExposureMaxEv = std::clamp(parseFloat(valStr, 8.0f), 0.0f, 16.0f); changed = true; }
            else if (pathLower == "tonemapautoexposurecompensation" || pathLower == "autoexposurecompensation") { projectSettings_.tonemapAutoExposureCompensation = std::clamp(parseFloat(valStr, 0.0f), -8.0f, 8.0f); changed = true; }
            else if (pathLower == "tonemapautoexposurespeedtobright" || pathLower == "autoexposurespeedtobright") { projectSettings_.tonemapAutoExposureSpeedToBright = std::clamp(parseFloat(valStr, 1.5f), 0.01f, 20.0f); changed = true; }
            else if (pathLower == "tonemapautoexposurespeedtodark" || pathLower == "autoexposurespeedtodark") { projectSettings_.tonemapAutoExposureSpeedToDark = std::clamp(parseFloat(valStr, 3.0f), 0.01f, 20.0f); changed = true; }
            else if (pathLower == "tonemapacesgamutcompression" || pathLower == "acesgamutcompression") { projectSettings_.tonemapAcesGamutCompression = parseBool(valStr); changed = true; }
            else if (pathLower == "tonemapacesstrength") { projectSettings_.tonemapAcesStrength = std::clamp(parseFloat(valStr, 1.0f), 0.0f, 4.0f); changed = true; }
            else if (pathLower == "tonemapacesshoulder") { projectSettings_.tonemapAcesShoulder = std::clamp(parseFloat(valStr, 0.5f), 0.05f, 8.0f); changed = true; }

            if (changed)
            {
                ClampProjectSettings(projectSettings_);
                MarkProjectDirty();
            }

            return changed;
        }

        // --------------------------------------------------------------------
        // Section 6: Node Lifecycle & Mutation Operations
        // --------------------------------------------------------------------

        int AddSceneNode(SceneNodeKind kind, std::string_view customName = "")
        {
            if (viewportMode_ == ViewportMode::Play)
            {
                return -1;
            }

            PushUndoSnapshot();
            SceneNodeState node{};
            node.kind = kind;
            node.name = customName.empty() ? NextSceneNodeName(kind) : std::string(customName);
            node.transform = DefaultAddedNodeTransform(kind);
            node.material = DefaultMaterialState();
            node.light = DefaultLightState(kind);
            if (kind == SceneNodeKind::SkyLight)
            {
                node.skyLight = DefaultSkyLightState();
            }
            if (kind == SceneNodeKind::DirectionalLight)
            {
                node.directionalLight = DirectionalLightState{};
            }
            node.postProcessVolume = DefaultPostProcessVolumeState();
            node.mobility = DefaultMobility(kind);
            node.physics = DefaultPhysicsState(kind);
            node.gameObjectId = AllocateGameObjectId();
            const entt::entity entity = CreateSceneNodeEntity(sceneRegistry_, std::move(node));
            SortSceneRegistry(sceneRegistry_);
            const int newIndex = SceneNodeIndexOfEntity(sceneRegistry_, entity);
            SetSingleSceneSelection(newIndex, false);
            MarkProjectDirty();
            return newIndex;
        }

        int DuplicateSceneNode(int index)
        {
            if (viewportMode_ == ViewportMode::Play || !IsValidSceneNodeIndex(index) || !IsSceneNodeRemovable(index))
            {
                return -1;
            }

            const entt::entity sourceEntity = SceneNodeEntityAtIndex(sceneRegistry_, index);
            if (sourceEntity == entt::null)
            {
                return -1;
            }

            const SceneNodeState* sourceNode = sceneRegistry_.try_get<const SceneNodeState>(sourceEntity);
            if (sourceNode == nullptr)
            {
                return -1;
            }

            PushUndoSnapshot();
            SceneNodeState clone = *sourceNode;
            clone.name += " (Copy)";
            clone.gameObjectId = AllocateGameObjectId();
            clone.transform.position[0] += 0.5f;
            clone.transform.position[2] += 0.5f;

            const entt::entity cloneEntity = CreateSceneNodeEntity(sceneRegistry_, std::move(clone));
            SortSceneRegistry(sceneRegistry_);
            const int newIndex = SceneNodeIndexOfEntity(sceneRegistry_, cloneEntity);
            SetSingleSceneSelection(newIndex, false);
            MarkProjectDirty();
            return newIndex;
        }

        void DuplicateSelectedSceneNodes()
        {
            if (viewportMode_ == ViewportMode::Play)
            {
                return;
            }

            std::vector<entt::entity> selectedEntities;
            ForEachSceneNode(sceneRegistry_, [&](const entt::entity entity, const SceneNodeState&, const int index)
                {
                    if (sceneRegistry_.all_of<SelectedSceneNodeTag>(entity) && IsSceneNodeRemovable(index))
                    {
                        selectedEntities.push_back(entity);
                    }
                });

            if (selectedEntities.empty())
            {
                return;
            }

            PushUndoSnapshot();
            ClearSceneSelection(false);

            for (const entt::entity entity : selectedEntities)
            {
                const SceneNodeState* node = sceneRegistry_.try_get<const SceneNodeState>(entity);
                if (node == nullptr)
                {
                    continue;
                }

                SceneNodeState clone = *node;
                clone.name += " (Copy)";
                clone.gameObjectId = AllocateGameObjectId();
                clone.transform.position[0] += 0.5f;
                clone.transform.position[2] += 0.5f;

                const entt::entity cloneEntity = CreateSceneNodeEntity(sceneRegistry_, std::move(clone));
                sceneRegistry_.emplace<SelectedSceneNodeTag>(cloneEntity);
            }

            SortSceneRegistry(sceneRegistry_);
            SanitizeSceneSelection();
            MarkProjectDirty();
        }

        bool DeleteSceneNode(int index)
        {
            if (viewportMode_ == ViewportMode::Play || !IsValidSceneNodeIndex(index) || !IsSceneNodeRemovable(index))
            {
                return false;
            }

            const entt::entity entity = SceneNodeEntityAtIndex(sceneRegistry_, index);
            if (entity == entt::null)
            {
                return false;
            }

            PushUndoSnapshot();
            sceneRegistry_.destroy(entity);
            ClearSceneSelection(false);
            SortSceneRegistry(sceneRegistry_);
            MarkProjectDirty();
            return true;
        }

        void DeleteSelectedSceneNodes()
        {
            if (viewportMode_ == ViewportMode::Play)
            {
                return;
            }

            std::vector<entt::entity> removableEntities;
            ForEachSceneNode(sceneRegistry_, [&](const entt::entity entity, const SceneNodeState&, const int index)
                {
                    if (sceneRegistry_.all_of<SelectedSceneNodeTag>(entity) && IsSceneNodeRemovable(index))
                    {
                        removableEntities.push_back(entity);
                    }
                });

            if (removableEntities.empty())
            {
                return;
            }

            PushUndoSnapshot();
            for (const entt::entity entity : removableEntities)
            {
                sceneRegistry_.destroy(entity);
            }
            ClearSceneSelection(false);
            SortSceneRegistry(sceneRegistry_);
            MarkProjectDirty();
        }

        void ClearUserSceneNodes()
        {
            if (viewportMode_ == ViewportMode::Play)
            {
                return;
            }

            std::vector<entt::entity> userEntities;
            ForEachSceneNode(sceneRegistry_, [&](const entt::entity entity, const SceneNodeState&, const int index)
                {
                    if (IsSceneNodeRemovable(index))
                    {
                        userEntities.push_back(entity);
                    }
                });

            if (userEntities.empty())
            {
                return;
            }

            PushUndoSnapshot();
            for (const entt::entity entity : userEntities)
            {
                sceneRegistry_.destroy(entity);
            }
            ClearSceneSelection(false);
            SortSceneRegistry(sceneRegistry_);
            MarkProjectDirty();
        }

        void SetSceneNodeTransform(int index, const TransformState& transform)
        {
            if (!IsValidSceneNodeIndex(index)) return;
            const entt::entity entity = SceneNodeEntityAtIndex(sceneRegistry_, index);
            if (entity == entt::null) return;
            SceneNodeState* node = sceneRegistry_.try_get<SceneNodeState>(entity);
            if (node == nullptr) return;

            BeginSceneEditTransaction();
            node->transform = transform;
            SanitizeSceneNodeState(*node);
            if (viewportMode_ == ViewportMode::Play && IsPhysicsConfigurableNodeKind(node->kind) && node->physics.simulate)
            {
                physics_.SetSceneBodyTransform(entity, node->transform);
            }
            MarkProjectDirty();
        }

        void SetSceneNodeMaterial(int index, const MaterialState& material)
        {
            if (!IsValidSceneNodeIndex(index)) return;
            const entt::entity entity = SceneNodeEntityAtIndex(sceneRegistry_, index);
            if (entity == entt::null) return;
            SceneNodeState* node = sceneRegistry_.try_get<SceneNodeState>(entity);
            if (node == nullptr) return;

            BeginSceneEditTransaction();
            node->material = material;
            SanitizeSceneNodeState(*node);
            MarkProjectDirty();
        }

        void SetSceneNodePhysics(int index, const PhysicsState& physics)
        {
            if (!IsValidSceneNodeIndex(index)) return;
            const entt::entity entity = SceneNodeEntityAtIndex(sceneRegistry_, index);
            if (entity == entt::null) return;
            SceneNodeState* node = sceneRegistry_.try_get<SceneNodeState>(entity);
            if (node == nullptr) return;

            BeginSceneEditTransaction();
            node->physics = physics;
            SanitizeSceneNodeState(*node);
            if (viewportMode_ == ViewportMode::Play && IsPhysicsConfigurableNodeKind(node->kind) && node->physics.simulate)
            {
                physics_.ApplySceneBodyPhysics(entity, node->physics);
            }
            MarkProjectDirty();
        }

        // --------------------------------------------------------------------
        // Section 7: Unified Simulation Lifecycle & Physics Sync
        // --------------------------------------------------------------------

        bool IsSimulationRunning() const
        {
            return viewportMode_ == ViewportMode::Play;
        }

        bool IsSimulationPaused() const
        {
            return viewportMode_ == ViewportMode::Play && simulationPaused_;
        }

        const char* SimulationStatusLabel() const
        {
            if (viewportMode_ != ViewportMode::Play)
            {
                return "Stopped";
            }

            return simulationPaused_ ? "Paused" : "Playing";
        }

        void StartSimulation()
        {
            NEO_LOG_INFO("Physics", "Starting play simulation.");
            if (viewportMode_ != ViewportMode::Play)
            {
                sceneRegistry_.clear<PlaySessionTransformBackupComponent>();
                sceneRegistry_.view<SceneNodeState>().each([&](const entt::entity entity, const SceneNodeState& node)
                    {
                        sceneRegistry_.emplace<PlaySessionTransformBackupComponent>(
                            entity,
                            PlaySessionTransformBackupComponent{ node.transform });
                    });
                EnsureMeshCollisionSettingsLoadedForScene();
                physics_.RebuildSceneBodies(sceneRegistry_, currentProject_.ContentPath(), meshCollisionSettings_);
                SetViewportMode(ViewportMode::Play);
            }

            simulationPaused_ = false;
            InitializeCustomSimulationTests();
            MarkProjectDirty();
            NEO_LOG_INFO("Physics", "Play simulation is running.");
        }

        void PauseSimulation()
        {
            if (viewportMode_ != ViewportMode::Play)
            {
                return;
            }

            simulationPaused_ = true;
            MarkProjectDirty();
        }

        void ResumeSimulation()
        {
            if (viewportMode_ != ViewportMode::Play)
            {
                return;
            }

            simulationPaused_ = false;
            MarkProjectDirty();
        }

        void ToggleSimulation()
        {
            if (viewportMode_ != ViewportMode::Play)
            {
                StartSimulation();
            }
            else if (simulationPaused_)
            {
                ResumeSimulation();
            }
            else
            {
                PauseSimulation();
            }
        }

        void StepSimulation(float deltaSeconds)
        {
            if (viewportMode_ != ViewportMode::Play || !simulationPaused_)
            {
                return;
            }

            physics_.Step(std::min(deltaSeconds, 0.1f));
            SyncSimulatedSceneNodesFromPhysics();
            UpdateCustomSimulationTests(deltaSeconds);
            MarkProjectDirty();
        }

        void StopSimulation()
        {
            if (viewportMode_ != ViewportMode::Play)
            {
                return;
            }

            viewportMode_ = ViewportMode::Edit;
            simulationPaused_ = false;
            ResetCustomSimulationTests();
            sceneRegistry_.view<SceneNodeState, PlaySessionTransformBackupComponent>().each(
                [&](const entt::entity, SceneNodeState& node, const PlaySessionTransformBackupComponent& backup)
                {
                    node.transform = backup.transform;
                });
            sceneRegistry_.clear<PlaySessionTransformBackupComponent>();
            physics_.ClearSceneBodies();
            MarkProjectDirty();
            NEO_LOG_INFO("Physics", "Play simulation stopped and restored.");
        }

        void SyncSimulatedSceneNodesFromPhysics()
        {
            if (!physics_.IsInitialized())
            {
                return;
            }

            sceneRegistry_.view<SceneNodeState>().each([&](const entt::entity entity, SceneNodeState& node)
                {
                    if (!IsPhysicsConfigurableNodeKind(node.kind) || !node.physics.simulate)
                    {
                        return;
                    }

                    TransformState physicsTransform = node.transform;
                    if (physics_.TryGetSceneBodyTransform(entity, physicsTransform))
                    {
                        node.transform.position = physicsTransform.position;
                        node.transform.rotation = physicsTransform.rotation;
                    }
                });
        }

        void ApplySceneNodeToRuntime(int index)
        {
            if (!IsValidSceneNodeIndex(index))
            {
                return;
            }

            const entt::entity entity = SceneNodeEntityAtIndex(sceneRegistry_, index);
            if (entity == entt::null)
            {
                return;
            }

            const SceneNodeState& node = sceneRegistry_.get<const SceneNodeState>(entity);
            if (IsPhysicsConfigurableNodeKind(node.kind) && node.physics.simulate)
            {
                physics_.SetSceneBodyTransform(entity, node.transform);
            }
        }

        void SyncRuntimeSceneNodes()
        {
            SyncCameraNodeFromCameraState();
        }

        void ApplySceneNodeEdits(SceneNodeState& node)
        {
            switch (node.kind)
            {
            case SceneNodeKind::EditorCamera:
                ApplyCameraNodeToCameraState();
                break;
            case SceneNodeKind::SceneCamera:
            case SceneNodeKind::StaticBox:
            case SceneNodeKind::StaticMesh:
            case SceneNodeKind::PhysicsFloor:
            default:
                break;
            }
        }

        bool GetLiveRigidBodyTransform(int index, TransformState& outTransform) const
        {
            if (!IsValidSceneNodeIndex(index)) return false;
            const entt::entity entity = SceneNodeEntityAtIndex(sceneRegistry_, index);
            if (entity == entt::null) return false;
            return physics_.TryGetSceneBodyTransform(entity, outTransform);
        }

        bool GetLiveRigidBodyVelocity(int index, Vec3& outLinearVelocity) const
        {
            if (!IsValidSceneNodeIndex(index)) return false;
            const entt::entity entity = SceneNodeEntityAtIndex(sceneRegistry_, index);
            if (entity == entt::null) return false;
            outLinearVelocity = physics_.GetSceneBodyVelocity(entity);
            return true;
        }

        // --------------------------------------------------------------------
        // Section 8: UI & Content Browser / Level Persistence Helpers
        // --------------------------------------------------------------------

        bool IsCtrlModifierDown() const
        {
            const bool* keyboardState = SDL_GetKeyboardState(nullptr);
            return keyboardState != nullptr
                && (keyboardState[SDL_SCANCODE_LCTRL] || keyboardState[SDL_SCANCODE_RCTRL]);
        }

        bool IsShiftModifierDown() const
        {
            const bool* keyboardState = SDL_GetKeyboardState(nullptr);
            return keyboardState != nullptr
                && (keyboardState[SDL_SCANCODE_LSHIFT] || keyboardState[SDL_SCANCODE_RSHIFT]);
        }

        void OpenCreateShaderPopup()
        {
            std::snprintf(createShaderName_.data(), createShaderName_.size(), "%s", "NewShader");
            createShaderPopupQueued_ = true;
        }

        void OpenCreateFolderPopup()
        {
            std::snprintf(createFolderName_.data(), createFolderName_.size(), "%s", "New Folder");
            createFolderPopupQueued_ = true;
        }

        void OpenCreateLevelPopup(bool duplicateCurrent)
        {
            std::snprintf(createLevelName_.data(), createLevelName_.size(), "%s", duplicateCurrent ? "Level Copy" : "NewLevel");
            createLevelDuplicateCurrent_ = duplicateCurrent;
            createLevelPopupQueued_ = true;
        }

        void SetContentFolder(std::string folder)
        {
            std::filesystem::path relativeFolder = std::filesystem::path(folder).lexically_normal();
            if (relativeFolder.is_absolute())
            {
                relativeFolder.clear();
            }
            std::string normalizedFolder = relativeFolder.generic_string();
            if (normalizedFolder == "." || normalizedFolder.rfind("../", 0) == 0 || normalizedFolder == "..")
            {
                normalizedFolder.clear();
            }

            contentFolder_ = normalizedFolder;
            selectedContentItem_ = -1;
            contentSearch_[0] = '\0';
            MarkProjectDirty();
        }

        std::vector<std::filesystem::path> EnumerateProjectLevels() const
        {
            std::vector<std::filesystem::path> levelPaths;
            if (!currentProject_.IsValid())
            {
                return levelPaths;
            }

            std::error_code ec;
            const std::filesystem::path scenesRoot = currentProject_.ScenesPath();
            if (!std::filesystem::exists(scenesRoot, ec) || ec || !std::filesystem::is_directory(scenesRoot, ec))
            {
                return levelPaths;
            }

            for (std::filesystem::recursive_directory_iterator it(scenesRoot, std::filesystem::directory_options::skip_permission_denied, ec), end;
                it != end && !ec;
                it.increment(ec))
            {
                const std::filesystem::directory_entry& entry = *it;
                if (!entry.is_regular_file(ec) || ec)
                {
                    ec.clear();
                    continue;
                }

                if (ToLowerAsciiCopy(entry.path().extension().generic_string()) == ".neo-level")
                {
                    levelPaths.push_back(entry.path().lexically_normal());
                }
            }

            std::sort(levelPaths.begin(), levelPaths.end(), [](const std::filesystem::path& left, const std::filesystem::path& right)
                {
                    return ToLowerAsciiCopy(left.generic_string()) < ToLowerAsciiCopy(right.generic_string());
                });
            return levelPaths;
        }

        void RefreshVisibleContentEntriesIfNeeded(const std::filesystem::path& contentRoot, const std::filesystem::path& currentFolderPath)
        {
            const std::string queryTextLower = ToLowerAsciiCopy(contentSearch_.data());
            const std::uint64_t assetGeneration = assetDatabase_.Generation();
            const std::uint64_t pendingLoads = assetDatabase_.PendingLoads();
            const bool cacheMatches =
                cachedVisibleContentRoot_ == contentRoot &&
                cachedVisibleContentFolder_ == contentFolder_ &&
                cachedVisibleContentSearch_ == queryTextLower &&
                cachedVisibleContentCategory_ == contentCategory_ &&
                cachedVisibleContentGeneration_ == assetGeneration &&
                cachedVisibleContentPendingLoads_ == pendingLoads;
            if (cacheMatches)
            {
                return;
            }

            visibleContentFolders_.clear();
            visibleContentAssets_.clear();
            visibleContentAssets_.reserve(assetDatabase_.EntryCount());

            std::error_code folderEc;
            if (!currentFolderPath.empty()
                && std::filesystem::exists(currentFolderPath, folderEc)
                && std::filesystem::is_directory(currentFolderPath, folderEc))
            {
                for (std::filesystem::directory_iterator it(currentFolderPath, std::filesystem::directory_options::skip_permission_denied, folderEc), end;
                    it != end && !folderEc;
                    it.increment(folderEc))
                {
                    const std::filesystem::directory_entry& entry = *it;
                    if (!entry.is_directory(folderEc) || folderEc)
                    {
                        folderEc.clear();
                        continue;
                    }

                    const std::string folderName = entry.path().filename().generic_string();
                    const std::string relativeFolder = entry.path().lexically_relative(contentRoot).generic_string();
                    const std::string folderSearchKey = ToLowerAsciiCopy(folderName + "\n" + relativeFolder + "\nFolder");
                    if (!queryTextLower.empty() && folderSearchKey.find(queryTextLower) == std::string::npos)
                    {
                        continue;
                    }

                    visibleContentFolders_.emplace_back(relativeFolder, folderName);
                }
            }

            std::sort(visibleContentFolders_.begin(), visibleContentFolders_.end(), [](const auto& left, const auto& right)
                {
                    return ToLowerAsciiCopy(left.second) < ToLowerAsciiCopy(right.second);
                });

            assetDatabase_.VisitEntries([&](const Neo::Core::AssetRecord& asset, std::size_t index)
                {
                    if (!MatchesContentCategory(asset, contentCategory_))
                    {
                        return;
                    }

                    const std::filesystem::path assetRelativePath(asset.relativePath);
                    const std::string assetParent = assetRelativePath.parent_path().generic_string();
                    if (assetParent != contentFolder_)
                    {
                        return;
                    }

                    if (!queryTextLower.empty() && asset.searchKeyLower.find(queryTextLower) == std::string::npos)
                    {
                        return;
                    }

                    visibleContentAssets_.emplace_back(index, asset);
                });

            cachedVisibleContentRoot_ = contentRoot;
            cachedVisibleContentFolder_ = contentFolder_;
            cachedVisibleContentSearch_ = queryTextLower;
            cachedVisibleContentCategory_ = contentCategory_;
            cachedVisibleContentGeneration_ = assetGeneration;
            cachedVisibleContentPendingLoads_ = pendingLoads;
            ++visibleContentLayoutGeneration_;
        }

        void ApplyPhysicsInspectorChange(int nodeIndex, bool rebuildBodies)
        {
            if (IsValidSceneNodeIndex(nodeIndex))
            {
                const entt::entity entity = SceneNodeEntityAtIndex(sceneRegistry_, nodeIndex);
                if (entity != entt::null)
                {
                    SanitizeSceneNodeState(sceneRegistry_.get<SceneNodeState>(entity));
                }
            }

            if (viewportMode_ == ViewportMode::Play)
            {
                if (rebuildBodies)
                {
                    EnsureMeshCollisionSettingsLoadedForScene();
                    physics_.RebuildSceneBodies(sceneRegistry_, currentProject_.ContentPath(), meshCollisionSettings_);
                }
                else if (IsValidSceneNodeIndex(nodeIndex))
                {
                    const entt::entity entity = SceneNodeEntityAtIndex(sceneRegistry_, nodeIndex);
                    if (entity != entt::null)
                    {
                        const SceneNodeState& node = sceneRegistry_.get<const SceneNodeState>(entity);
                        physics_.ApplySceneBodyPhysics(entity, node.physics);
                    }
                }
            }
            else
            {
                BeginSceneEditTransaction();
            }

            MarkProjectDirty();
        }

        static std::string MeshAssetSettingsKey(const std::string& relativePath)
        {
            return ToLowerAsciiCopy(std::filesystem::path(relativePath).lexically_normal().generic_string());
        }

        void RebuildPhysicsBodiesIfPlaying()
        {
            if (viewportMode_ == ViewportMode::Play)
            {
                EnsureMeshCollisionSettingsLoadedForScene();
                physics_.RebuildSceneBodies(sceneRegistry_, currentProject_.ContentPath(), meshCollisionSettings_);
            }
        }

        static const char* StaticMeshPreviewModeLabel(StaticMeshPreviewMode mode)
        {
            return mode == StaticMeshPreviewMode::Solid ? "Solid" : "Wireframe";
        }

        // --------------------------------------------------------------------
        // Section 9: Modular Simulation Test Hooks
        // --------------------------------------------------------------------

        void InitializeCustomSimulationTests()
        {
            if (launchOptions_.physicsTestBalls)
            {
                InitializePhysicsBallTest();
            }
        }

        void UpdateCustomSimulationTests(float deltaSeconds)
        {
            if (launchOptions_.physicsTestBalls)
            {
                UpdatePhysicsBallTest(deltaSeconds);
            }
        }

        void ResetCustomSimulationTests()
        {
            if (launchOptions_.physicsTestBalls)
            {
                ResetPhysicsBallTest();
            }
        }

        // --------------------------------------------------------------------
        // Section 10: Ball Physics Test Implementation (Sample-Specific)
        // --------------------------------------------------------------------

        bool IsPhysicsBallTestNode(const SceneNodeState& node) const
        {
            if (node.kind != SceneNodeKind::StaticMesh || node.assetPath.empty())
            {
                return false;
            }

            const std::string assetStem = ToLowerAsciiCopy(std::filesystem::path(node.assetPath).stem().generic_string());
            return assetStem == "physicsball";
        }

        void ResetPhysicsBallTest()
        {
            for (const entt::entity entity : physicsBallTest_.runtimePoolEntities)
            {
                if (entity != entt::null && sceneRegistry_.valid(entity))
                {
                    sceneRegistry_.destroy(entity);
                }
            }

            physicsBallTest_.active = false;
            physicsBallTest_.spawnAccumulator = 0.0f;
            physicsBallTest_.nextPoolIndex = 0;
            physicsBallTest_.totalSpawned = 0;
            physicsBallTest_.pool.clear();
            physicsBallTest_.runtimePoolEntities.clear();
        }

        void SpawnPhysicsTestBall()
        {
            if (!physicsBallTest_.active || physicsBallTest_.pool.empty())
            {
                return;
            }

            const std::size_t poolIndex = physicsBallTest_.nextPoolIndex % physicsBallTest_.pool.size();
            physicsBallTest_.nextPoolIndex = (poolIndex + 1) % physicsBallTest_.pool.size();
            const entt::entity entity = physicsBallTest_.pool[poolIndex];
            SceneNodeState* node = sceneRegistry_.try_get<SceneNodeState>(entity);
            if (node == nullptr)
            {
                return;
            }

            constexpr float kPi = 3.14159265358979323846f;
            const std::uint64_t spawnNumber = physicsBallTest_.totalSpawned++;
            const std::size_t laneIndex = static_cast<std::size_t>(spawnNumber % 9u);
            const float lane = static_cast<float>(laneIndex) - 4.0f;
            const float phase = static_cast<float>(spawnNumber % 17u) / 17.0f;
            const float phaseAngle = phase * kPi * 2.0f;

            TransformState spawnTransform = node->transform;
            spawnTransform.position =
            {
                lane * 1.05f,
                8.5f + static_cast<float>((spawnNumber / 9u) % 3u) * 0.45f,
                0.5f + std::sin(phaseAngle) * 1.6f
            };
            spawnTransform.rotation = { 0.0f, phase * 360.0f, 0.0f };
            physics_.SetSceneBodyTransform(entity, spawnTransform);

            const float lateralVelocity = std::sin(phaseAngle) * 2.0f + std::cos(phaseAngle * 0.5f) * 0.65f;
            const float forwardVelocity = 0.8f + std::cos(phaseAngle) * 0.6f;
            const float downwardVelocity = -2.0f - static_cast<float>(spawnNumber % 3u) * 0.35f;
            const float spin = 4.0f + static_cast<float>(spawnNumber % 5u) * 0.75f;
            physics_.SetSceneBodyVelocity(
                entity,
                Vec3(lateralVelocity, downwardVelocity, forwardVelocity),
                Vec3(std::cos(phaseAngle) * spin * 0.7f, spin, std::sin(phaseAngle) * spin * 0.8f));

            if (physicsBallTest_.totalSpawned == 1 || physicsBallTest_.totalSpawned % 32u == 0u)
            {
                NEO_LOG_INFOF(
                    "Physics",
                    "Physics ball spawned. Count=%llu PoolIndex=%zu PoolSize=%zu.",
                    static_cast<unsigned long long>(physicsBallTest_.totalSpawned),
                    poolIndex,
                    physicsBallTest_.pool.size());
            }
        }

        void InitializePhysicsBallTest()
        {
            if (!launchOptions_.physicsTestBalls || physicsBallTest_.active)
            {
                return;
            }

            physicsBallTest_.pool.clear();
            ForEachSceneNode(sceneRegistry_, [&](const entt::entity entity, const SceneNodeState& node, const int)
                {
                    if (IsPhysicsBallTestNode(node))
                    {
                        physicsBallTest_.pool.push_back(entity);
                    }
                });

            if (physicsBallTest_.pool.empty())
            {
                NEO_LOG_WARNING("Physics", "Ball physics test requested, but no PhysicsBall mesh nodes were found.");
                return;
            }

            constexpr std::size_t kPhysicsBallPoolSize = 17920;
            const std::vector<entt::entity> initialTemplateEntities = physicsBallTest_.pool;
            const std::size_t initialTemplateCount = initialTemplateEntities.size();
            const entt::entity primaryTemplateEntity = initialTemplateEntities.front();
            const SceneNodeState* primaryTemplateNode = sceneRegistry_.try_get<const SceneNodeState>(primaryTemplateEntity);
            PhysicsState physicsBallTestPhysics = primaryTemplateNode != nullptr ? primaryTemplateNode->physics : PhysicsState{};
            physicsBallTestPhysics.simulate = true;
            physicsBallTestPhysics.friction = 0.38f;
            physicsBallTestPhysics.restitution = 0.72f;
            physicsBallTestPhysics.linearDamping = 0.012f;
            physicsBallTestPhysics.angularDamping = 0.008f;
            physicsBallTestPhysics.keepUpright = false;
            physicsBallTestPhysics.allowSleeping = false;
            physicsBallTestPhysics.gravityFactor = 1.15f;
            physicsBallTestPhysics.maxLinearVelocity = 150.0f;
            physicsBallTestPhysics.maxAngularVelocity = 5400.0f;

            if (primaryTemplateNode != nullptr && physicsBallTest_.pool.size() < kPhysicsBallPoolSize)
            {
                constexpr std::array<std::array<float, 3>, 8> kFallbackColorPalette = {{
                    { 0.85f, 0.18f, 0.12f },
                    { 0.12f, 0.42f, 0.95f },
                    { 0.15f, 0.78f, 0.36f },
                    { 0.95f, 0.75f, 0.12f },
                    { 0.90f, 0.45f, 0.10f },
                    { 0.65f, 0.20f, 0.85f },
                    { 0.10f, 0.75f, 0.80f },
                    { 0.80f, 0.80f, 0.80f }
                }};

                const std::size_t additionalBallCount = kPhysicsBallPoolSize - physicsBallTest_.pool.size();
                physicsBallTest_.runtimePoolEntities.reserve(additionalBallCount);
                for (std::size_t index = 0; index < additionalBallCount; ++index)
                {
                    const entt::entity templateEntity = initialTemplateEntities[index % initialTemplateCount];
                    const SceneNodeState* templateNode = sceneRegistry_.try_get<const SceneNodeState>(templateEntity);
                    SceneNodeState runtimeBall = templateNode != nullptr ? *templateNode : *primaryTemplateNode;
                    runtimeBall.physics = physicsBallTestPhysics;
                    runtimeBall.name = "PhysicsBall_Runtime_" + std::to_string(index + 1);
                    runtimeBall.gameObjectId = AllocateGameObjectId();
                    if (initialTemplateCount == 1)
                    {
                        runtimeBall.material.baseColorTint = kFallbackColorPalette[index % kFallbackColorPalette.size()];
                    }
                    const entt::entity runtimeEntity = CreateSceneNodeEntity(sceneRegistry_, std::move(runtimeBall));
                    sceneRegistry_.emplace<RuntimeOnlySceneNodeTag>(runtimeEntity);
                    physicsBallTest_.pool.push_back(runtimeEntity);
                    physicsBallTest_.runtimePoolEntities.push_back(runtimeEntity);
                }
                SortSceneRegistry(sceneRegistry_);

                EnsureMeshCollisionSettingsLoadedForScene();
                physics_.RebuildSceneBodies(sceneRegistry_, currentProject_.ContentPath(), meshCollisionSettings_);
            }

            physicsBallTest_.active = true;
            physicsBallTest_.spawnAccumulator = 0.0f;
            physicsBallTest_.nextPoolIndex = 0;
            physicsBallTest_.totalSpawned = 0;

            for (std::size_t index = 0; index < physicsBallTest_.pool.size(); ++index)
            {
                const entt::entity entity = physicsBallTest_.pool[index];
                SceneNodeState* node = sceneRegistry_.try_get<SceneNodeState>(entity);
                if (node == nullptr)
                {
                    continue;
                }

                TransformState parkedTransform = node->transform;
                parkedTransform.position = { 0.0f, -1000.0f - static_cast<float>(index) * 2.0f, 0.0f };
                parkedTransform.rotation = { 0.0f, 0.0f, 0.0f };
                physics_.SetSceneBodyTransform(entity, parkedTransform);
                physics_.DeactivateSceneBody(entity);
            }

            NEO_LOG_INFOF("Physics", "Physics ball spawner initialized. PoolSize=%zu Interval=0.033s.", physicsBallTest_.pool.size());
            SpawnPhysicsTestBall();
        }

        void UpdatePhysicsBallTest(float deltaSeconds)
        {
            if (!physicsBallTest_.active || viewportMode_ != ViewportMode::Play || simulationPaused_)
            {
                return;
            }

            if (!std::isfinite(deltaSeconds) || deltaSeconds <= 0.0f)
            {
                return;
            }

            constexpr float kSpawnInterval = 1.0f / 30.0f;
            physicsBallTest_.spawnAccumulator += std::min(deltaSeconds, 0.25f);
            int spawnCount = 0;
            while (physicsBallTest_.spawnAccumulator >= kSpawnInterval && spawnCount < 4)
            {
                physicsBallTest_.spawnAccumulator -= kSpawnInterval;
                SpawnPhysicsTestBall();
                ++spawnCount;
            }
        }
