    class ObjectLayerPairFilterImpl final : public ObjectLayerPairFilter
    {
    public:
        bool ShouldCollide(ObjectLayer object1, ObjectLayer object2) const override
        {
            switch (object1)
            {
            case PhysicsLayers::NON_MOVING:
                return object2 == PhysicsLayers::MOVING;
            case PhysicsLayers::MOVING:
                return object2 != PhysicsLayers::NO_COLLISION;
            case PhysicsLayers::NO_COLLISION:
                return false;
            default:
                JPH_ASSERT(false);
                return false;
            }
        }
    };

    namespace BroadPhaseLayers
    {
        static constexpr BroadPhaseLayer NON_MOVING(0);
        static constexpr BroadPhaseLayer MOVING(1);
        static constexpr uint NUM_LAYERS(2);
    }

    class BPLayerInterfaceImpl final : public BroadPhaseLayerInterface
    {
    public:
        BPLayerInterfaceImpl()
        {
            mObjectToBroadPhase[PhysicsLayers::NON_MOVING] = BroadPhaseLayers::NON_MOVING;
            mObjectToBroadPhase[PhysicsLayers::MOVING] = BroadPhaseLayers::MOVING;
            mObjectToBroadPhase[PhysicsLayers::NO_COLLISION] = BroadPhaseLayers::MOVING;
        }

        uint GetNumBroadPhaseLayers() const override
        {
            return BroadPhaseLayers::NUM_LAYERS;
        }

        BroadPhaseLayer GetBroadPhaseLayer(ObjectLayer inLayer) const override
        {
            JPH_ASSERT(inLayer < PhysicsLayers::NUM_LAYERS);
            return mObjectToBroadPhase[inLayer];
        }

#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
        const char* GetBroadPhaseLayerName(BroadPhaseLayer inLayer) const override
        {
            switch ((BroadPhaseLayer::Type)inLayer)
            {
            case (BroadPhaseLayer::Type)BroadPhaseLayers::NON_MOVING:
                return "NON_MOVING";
            case (BroadPhaseLayer::Type)BroadPhaseLayers::MOVING:
                return "MOVING";
            default:
                JPH_ASSERT(false);
                return "INVALID";
            }
        }
#endif

    private:
        BroadPhaseLayer mObjectToBroadPhase[PhysicsLayers::NUM_LAYERS];
    };

    class ObjectVsBroadPhaseLayerFilterImpl final : public ObjectVsBroadPhaseLayerFilter
    {
    public:
        bool ShouldCollide(ObjectLayer layer1, BroadPhaseLayer layer2) const override
        {
            switch (layer1)
            {
            case PhysicsLayers::NON_MOVING:
                return layer2 == BroadPhaseLayers::MOVING;
            case PhysicsLayers::MOVING:
                return true;
            case PhysicsLayers::NO_COLLISION:
                return false;
            default:
                JPH_ASSERT(false);
                return false;
            }
        }
    };

    class PhysicsWorld
    {
    public:
        void Initialize()
        {
            if (initialized_)
            {
                return;
            }

            RegisterDefaultAllocator();
            Trace = TraceImpl;
#ifdef JPH_ENABLE_ASSERTS
            AssertFailed = AssertFailedImpl;
#endif

            Factory::sInstance = new Factory();
            factoryCreated_ = true;
            RegisterTypes();
            typesRegistered_ = true;

            tempAllocator_ = std::make_unique<TempAllocatorImpl>(10 * 1024 * 1024);
            jobSystem_ = std::make_unique<JobSystemThreadPool>(
                cMaxPhysicsJobs,
                cMaxPhysicsBarriers,
                static_cast<int>(GetPhysicsThreadCount()));

            physicsSystem_.Init(
                kPhysicsMaxBodies,
                kPhysicsBodyMutexes,
                kPhysicsMaxBodyPairs,
                kPhysicsMaxContactConstraints,
                broadPhaseLayerInterface_,
                objectVsBroadPhaseLayerFilter_,
                objectLayerPairFilter_);

            physicsSystem_.OptimizeBroadPhase();
            initialized_ = true;
        }

        void Shutdown()
        {
            const bool needsCleanup = initialized_ || factoryCreated_ || typesRegistered_ || !sceneBodies_.empty();
            if (!needsCleanup)
            {
                return;
            }

            ClearSceneBodies();

            if (typesRegistered_)
            {
                UnregisterTypes();
                typesRegistered_ = false;
            }

            if (factoryCreated_)
            {
                delete Factory::sInstance;
                Factory::sInstance = nullptr;
                factoryCreated_ = false;
            }

            initialized_ = false;
        }

        void Step(float deltaSeconds)
        {
            if (!initialized_)
            {
                return;
            }

            accumulator_ += deltaSeconds;
            substepsThisFrame_ = 0;

            while (accumulator_ >= kPhysicsFixedDelta && substepsThisFrame_ < kPhysicsMaxSubsteps)
            {
                physicsSystem_.Update(kPhysicsFixedDelta, 1, tempAllocator_.get(), jobSystem_.get());
                accumulator_ -= kPhysicsFixedDelta;
                ++substepsThisFrame_;
            }
        }

        void RebuildSceneBodies(
            const entt::registry& sceneRegistry,
            const std::filesystem::path& contentRoot,
            const std::unordered_map<std::string, MeshCollisionSettings>& meshCollisionSettings)
        {
            if (!initialized_)
            {
                return;
            }

            ClearSceneBodies();
            sceneBodyEntities_.clear();

            BodyInterface& bodyInterface = physicsSystem_.GetBodyInterface();
            ForEachSceneNode(sceneRegistry, [&](const entt::entity entity, const SceneNodeState& node, const int)
            {
                sceneBodyEntities_.push_back(entity);
                const MeshCollisionSettings meshCollision = MeshCollisionSettingsForNode(node, meshCollisionSettings);
                const bool hasStaticMeshCollision = node.kind == SceneNodeKind::StaticMesh
                    && !node.assetPath.empty()
                    && meshCollision.mode != MeshCollisionMode::None;
                const bool hasPrimitiveCubeCollision = node.kind == SceneNodeKind::DynamicBox
                    || node.kind == SceneNodeKind::StaticBox;
                const bool hasSimulatedBody = IsPhysicsConfigurableNodeKind(node.kind) && node.physics.simulate;
                if (!hasSimulatedBody && !hasStaticMeshCollision && !hasPrimitiveCubeCollision)
                {
                    return;
                }

                ShapeRefC bodyShape = CreateSceneBodyShape(contentRoot, node, meshCollision);
                if (bodyShape == nullptr)
                {
                    return;
                }

                const bool dynamicBody = hasSimulatedBody;
                ObjectLayer objectLayer = dynamicBody ? PhysicsLayers::MOVING : PhysicsLayers::NON_MOVING;
                if (node.kind == SceneNodeKind::StaticMesh
                    && dynamicBody
                    && meshCollision.mode == MeshCollisionMode::None)
                {
                    objectLayer = PhysicsLayers::NO_COLLISION;
                }

                BodyCreationSettings bodySettings(
                    bodyShape,
                    RVec3(node.transform.position[0], node.transform.position[1], node.transform.position[2]),
                    ToPhysicsRotation(node.transform.rotation),
                    dynamicBody ? EMotionType::Dynamic : EMotionType::Static,
                    objectLayer);

                bodySettings.mFriction = node.physics.friction;
                bodySettings.mRestitution = node.physics.restitution;
                if (dynamicBody)
                {
                    bodySettings.mLinearDamping = std::max(0.0f, node.physics.linearDamping);
                    bodySettings.mAngularDamping = std::max(0.0f, node.physics.angularDamping);
                    bodySettings.mOverrideMassProperties = EOverrideMassProperties::CalculateInertia;
                    bodySettings.mMassPropertiesOverride.mMass = std::max(0.001f, node.physics.mass);
                }

                const BodyID bodyId = bodyInterface.CreateAndAddBody(bodySettings, dynamicBody ? EActivation::Activate : EActivation::DontActivate);
                if (dynamicBody)
                {
                    bodyInterface.SetLinearAndAngularVelocity(bodyId, Vec3::sZero(), Vec3::sZero());
                }
                sceneBodies_.emplace(entt::to_integral(entity), bodyId);
            });

            physicsSystem_.OptimizeBroadPhase();
            accumulator_ = 0.0f;
            substepsThisFrame_ = 0;
        }

        void ClearSceneBodies()
        {
            if (!initialized_ || sceneBodies_.empty())
            {
                sceneBodies_.clear();
                sceneBodyEntities_.clear();
                return;
            }

            BodyInterface& bodyInterface = physicsSystem_.GetBodyInterface();
            for (const auto& pair : sceneBodies_)
            {
                bodyInterface.RemoveBody(pair.second);
                bodyInterface.DestroyBody(pair.second);
            }
            sceneBodies_.clear();
            sceneBodyEntities_.clear();
            accumulator_ = 0.0f;
            substepsThisFrame_ = 0;
        }

        bool TryGetSceneBodyTransform(int sceneNodeIndex, TransformState& outTransform) const
        {
            const entt::entity entity = SceneEntityForBodyIndex(sceneNodeIndex);
            return entity != entt::null ? TryGetSceneBodyTransform(entity, outTransform) : false;
        }

        bool TryGetSceneBodyTransform(entt::entity entity, TransformState& outTransform) const
        {
            if (!initialized_)
            {
                return false;
            }

            const BodyID* bodyId = FindBodyId(entity);
            if (bodyId == nullptr)
            {
                return false;
            }

            const BodyInterface& bodyInterface = physicsSystem_.GetBodyInterface();
            const RVec3 position = bodyInterface.GetPosition(*bodyId);
            const Vec3 rotationRadians = bodyInterface.GetRotation(*bodyId).GetEulerAngles();
            outTransform.position =
            {
                static_cast<float>(position.GetX()),
                static_cast<float>(position.GetY()),
                static_cast<float>(position.GetZ())
            };
            outTransform.rotation =
            {
                RadiansToDegrees(rotationRadians.GetX()),
                RadiansToDegrees(rotationRadians.GetY()),
                RadiansToDegrees(rotationRadians.GetZ())
            };
            return true;
        }

        Vec3 GetSceneBodyVelocity(entt::entity entity) const
        {
            if (!initialized_)
            {
                return Vec3::sZero();
            }

            const BodyID* bodyId = FindBodyId(entity);
            return bodyId != nullptr ? physicsSystem_.GetBodyInterface().GetLinearVelocity(*bodyId) : Vec3::sZero();
        }

        Vec3 GetSceneBodyVelocity(int sceneNodeIndex) const
        {
            const entt::entity entity = SceneEntityForBodyIndex(sceneNodeIndex);
            return entity != entt::null ? GetSceneBodyVelocity(entity) : Vec3::sZero();
        }

        void SetSceneBodyTransform(entt::entity entity, const TransformState& transform)
        {
            if (!initialized_)
            {
                return;
            }

            const BodyID* bodyId = FindBodyId(entity);
            if (bodyId == nullptr)
            {
                return;
            }

            BodyInterface& bodyInterface = physicsSystem_.GetBodyInterface();
            bodyInterface.SetPositionAndRotation(
                *bodyId,
                RVec3(transform.position[0], transform.position[1], transform.position[2]),
                ToPhysicsRotation(transform.rotation),
                EActivation::Activate);
            bodyInterface.SetLinearAndAngularVelocity(*bodyId, Vec3::sZero(), Vec3::sZero());
        }

        void SetSceneBodyTransform(int sceneNodeIndex, const TransformState& transform)
        {
            const entt::entity entity = SceneEntityForBodyIndex(sceneNodeIndex);
            if (entity != entt::null)
            {
                SetSceneBodyTransform(entity, transform);
            }
        }

        void ApplySceneBodyPhysics(entt::entity entity, const PhysicsState& physics)
        {
            if (!initialized_)
            {
                return;
            }

            const BodyID* bodyId = FindBodyId(entity);
            if (bodyId == nullptr)
            {
                return;
            }

            BodyInterface& bodyInterface = physicsSystem_.GetBodyInterface();
            bodyInterface.SetFriction(*bodyId, physics.friction);
            bodyInterface.SetRestitution(*bodyId, physics.restitution);

            BodyLockWrite lock(physicsSystem_.GetBodyLockInterface(), *bodyId);
            if (lock.Succeeded())
            {
                Body& lockedBody = lock.GetBody();
                MotionProperties* motion = lockedBody.GetMotionPropertiesUnchecked();
                if (motion != nullptr)
                {
                    motion->SetLinearDamping(std::max(0.0f, physics.linearDamping));
                    motion->SetAngularDamping(std::max(0.0f, physics.angularDamping));
                    motion->ScaleToMass(std::max(0.001f, physics.mass));
                }
            }

            bodyInterface.ActivateBody(*bodyId);
        }

        void ApplySceneBodyPhysics(int sceneNodeIndex, const PhysicsState& physics)
        {
            const entt::entity entity = SceneEntityForBodyIndex(sceneNodeIndex);
            if (entity != entt::null)
            {
                ApplySceneBodyPhysics(entity, physics);
            }
        }

        RVec3 GetDynamicBoxPosition() const
        {
            if (!sceneBodies_.empty())
            {
                TransformState transform{};
                if (TryGetSceneBodyTransform(static_cast<entt::entity>(sceneBodies_.begin()->first), transform))
                {
                    return RVec3(transform.position[0], transform.position[1], transform.position[2]);
                }
            }
            return RVec3(0.0, 0.0, 0.0);
        }

        Vec3 GetDynamicBoxVelocity() const
        {
            return !sceneBodies_.empty()
                ? GetSceneBodyVelocity(static_cast<entt::entity>(sceneBodies_.begin()->first))
                : Vec3::sZero();
        }

        void SetDynamicBoxPosition(const Vec3f& position)
        {
            TransformState transform{};
            transform.position = { position.x, position.y, position.z };
            transform.rotation = { 0.0f, 0.0f, 0.0f };
            transform.scale = { 1.0f, 1.0f, 1.0f };
            if (!sceneBodies_.empty())
            {
                SetSceneBodyTransform(static_cast<entt::entity>(sceneBodies_.begin()->first), transform);
            }
        }

        bool IsInitialized() const
        {
            return initialized_;
        }

        int GetSubstepsThisFrame() const
        {
            return substepsThisFrame_;
        }

    private:
        static float DegreesToRadians(float degrees)
        {
            return degrees * kPhysicsPi / 180.0f;
        }

        static float RadiansToDegrees(float radians)
        {
            return radians * 180.0f / kPhysicsPi;
        }

        static Quat ToPhysicsRotation(const std::array<float, 3>& rotationDegrees)
        {
            return Quat::sEulerAngles(Vec3(
                DegreesToRadians(rotationDegrees[0]),
                DegreesToRadians(rotationDegrees[1]),
                DegreesToRadians(rotationDegrees[2])));
        }

        const BodyID* FindBodyId(entt::entity entity) const
        {
            const auto it = sceneBodies_.find(entt::to_integral(entity));
            return it != sceneBodies_.end() ? &it->second : nullptr;
        }

        entt::entity SceneEntityForBodyIndex(int sceneNodeIndex) const
        {
            if (sceneNodeIndex < 0 || static_cast<std::size_t>(sceneNodeIndex) >= sceneBodyEntities_.size())
            {
                return entt::null;
            }

            return sceneBodyEntities_[static_cast<std::size_t>(sceneNodeIndex)];
        }

        static std::string MeshCollisionKey(const std::string& assetPath)
        {
            return ToLowerAsciiCopy(std::filesystem::path(assetPath).lexically_normal().generic_string());
        }

        static MeshCollisionSettings MeshCollisionSettingsForNode(
            const SceneNodeState& node,
            const std::unordered_map<std::string, MeshCollisionSettings>& meshCollisionSettings)
        {
            if (node.kind != SceneNodeKind::StaticMesh || node.assetPath.empty())
            {
                return {};
            }

            const auto it = meshCollisionSettings.find(MeshCollisionKey(node.assetPath));
            return it != meshCollisionSettings.end() ? it->second : MeshCollisionSettings{};
        }

        static ShapeRefC CreateBoxShapeRef(const Vec3& halfExtent)
        {
            BoxShapeSettings settings(halfExtent);
            ShapeSettings::ShapeResult result = settings.Create();
            return result.HasError() ? ShapeRefC{} : result.Get();
        }

        static ShapeRefC CreateSphereShapeRef(float radius)
        {
            SphereShapeSettings settings(std::max(0.025f, radius));
            ShapeSettings::ShapeResult result = settings.Create();
            return result.HasError() ? ShapeRefC{} : result.Get();
        }

        static ShapeRefC CreateCapsuleShapeRef(float halfHeight, float radius)
        {
            CapsuleShapeSettings settings(std::max(0.0f, halfHeight), std::max(0.025f, radius));
            ShapeSettings::ShapeResult result = settings.Create();
            return result.HasError() ? ShapeRefC{} : result.Get();
        }

        static ShapeRefC CreateTransformedShapeRef(const ShapeRefC& shape, const Vec3& center, const Quat& rotation)
        {
            if (shape == nullptr)
            {
                return {};
            }

            if (std::abs(center.GetX()) < 0.0001f &&
                std::abs(center.GetY()) < 0.0001f &&
                std::abs(center.GetZ()) < 0.0001f &&
                std::abs(rotation.GetX()) < 0.0001f &&
                std::abs(rotation.GetY()) < 0.0001f &&
                std::abs(rotation.GetZ()) < 0.0001f &&
                std::abs(rotation.GetW() - 1.0f) < 0.0001f)
            {
                return shape;
            }

            RotatedTranslatedShapeSettings transformedSettings(center, rotation, shape.GetPtr());
            ShapeSettings::ShapeResult result = transformedSettings.Create();
            return result.HasError() ? ShapeRefC{} : result.Get();
        }

        static ShapeRefC CreateTranslatedBoxShapeRef(const Vec3& halfExtent, const Vec3& center)
        {
            ShapeRefC boxShape = CreateBoxShapeRef(halfExtent);
            return CreateTransformedShapeRef(boxShape, center, Quat::sIdentity());
        }

        static Vec3 ScaledBoxHalfExtent(const Bounds3f& bounds, const TransformState& transform)
        {
            const float sizeX = bounds.valid ? std::max(0.05f, bounds.max.x - bounds.min.x) : 1.0f;
            const float sizeY = bounds.valid ? std::max(0.05f, bounds.max.y - bounds.min.y) : 1.0f;
            const float sizeZ = bounds.valid ? std::max(0.05f, bounds.max.z - bounds.min.z) : 1.0f;
            return Vec3(
                std::max(0.025f, sizeX * std::abs(transform.scale[0]) * 0.5f),
                std::max(0.025f, sizeY * std::abs(transform.scale[1]) * 0.5f),
                std::max(0.025f, sizeZ * std::abs(transform.scale[2]) * 0.5f));
        }

        static Vec3 ScaledBoxCenter(const Bounds3f& bounds, const TransformState& transform)
        {
            if (!bounds.valid)
            {
                return Vec3::sZero();
            }

            return Vec3(
                ((bounds.min.x + bounds.max.x) * 0.5f) * transform.scale[0],
                ((bounds.min.y + bounds.max.y) * 0.5f) * transform.scale[1],
                ((bounds.min.z + bounds.max.z) * 0.5f) * transform.scale[2]);
        }

        static ShapeRefC CreateStaticMeshBoxShape(
            const std::filesystem::path& meshPath,
            const SceneNodeState& node,
            const MeshCollisionSettings& settings)
        {
            if (settings.mode == MeshCollisionMode::CustomBox)
            {
                const Vec3 halfExtent(
                    std::max(0.025f, settings.customBoxHalfExtent[0] * std::abs(node.transform.scale[0])),
                    std::max(0.025f, settings.customBoxHalfExtent[1] * std::abs(node.transform.scale[1])),
                    std::max(0.025f, settings.customBoxHalfExtent[2] * std::abs(node.transform.scale[2])));
                const Vec3 center(
                    settings.customBoxCenter[0] * node.transform.scale[0],
                    settings.customBoxCenter[1] * node.transform.scale[1],
                    settings.customBoxCenter[2] * node.transform.scale[2]);
                return CreateTransformedShapeRef(CreateBoxShapeRef(halfExtent), center, ToPhysicsRotation(settings.customShapeRotation));
            }

            if (settings.mode == MeshCollisionMode::CustomSphere)
            {
                const float instanceScale = std::max({
                    std::abs(node.transform.scale[0]),
                    std::abs(node.transform.scale[1]),
                    std::abs(node.transform.scale[2]) });
                const Vec3 center(
                    settings.customBoxCenter[0] * node.transform.scale[0],
                    settings.customBoxCenter[1] * node.transform.scale[1],
                    settings.customBoxCenter[2] * node.transform.scale[2]);
                return CreateTransformedShapeRef(
                    CreateSphereShapeRef(settings.customSphereRadius * instanceScale),
                    center,
                    ToPhysicsRotation(settings.customShapeRotation));
            }

            if (settings.mode == MeshCollisionMode::CustomCapsule)
            {
                const float radiusScale = std::max(std::abs(node.transform.scale[0]), std::abs(node.transform.scale[2]));
                const float heightScale = std::abs(node.transform.scale[1]);
                const Vec3 center(
                    settings.customBoxCenter[0] * node.transform.scale[0],
                    settings.customBoxCenter[1] * node.transform.scale[1],
                    settings.customBoxCenter[2] * node.transform.scale[2]);
                return CreateTransformedShapeRef(
                    CreateCapsuleShapeRef(settings.customCapsuleHalfHeight * heightScale, settings.customCapsuleRadius * radiusScale),
                    center,
                    ToPhysicsRotation(settings.customShapeRotation));
            }

            Bounds3f bounds{};
            Neo::Assets::ImportedModel importedModel;
            std::string errorMessage;
            if (Neo::Assets::LoadModel(meshPath, importedModel, errorMessage))
            {
                for (const Neo::Assets::ImportedSubmesh& submesh : importedModel.submeshes)
                {
                    for (const Neo::Assets::ImportedVertex& vertex : submesh.vertices)
                    {
                        ExpandBounds(bounds, Vec3f{ vertex.position[0], vertex.position[1], vertex.position[2] });
                    }
                }
            }

            return CreateTranslatedBoxShapeRef(ScaledBoxHalfExtent(bounds, node.transform), ScaledBoxCenter(bounds, node.transform));
        }

        static ShapeRefC CreateStaticMeshComplexShape(const std::filesystem::path& meshPath, const SceneNodeState& node)
        {
            Neo::Assets::ImportedModel importedModel;
            std::string errorMessage;
            if (!Neo::Assets::LoadModel(meshPath, importedModel, errorMessage))
            {
                return {};
            }

            MeshShapeSettings meshSettings;
            for (const Neo::Assets::ImportedSubmesh& submesh : importedModel.submeshes)
            {
                if (submesh.vertices.empty() || submesh.indices.size() < 3)
                {
                    continue;
                }

                const uint32 baseVertex = static_cast<uint32>(meshSettings.mTriangleVertices.size());
                meshSettings.mTriangleVertices.reserve(meshSettings.mTriangleVertices.size() + submesh.vertices.size());
                for (const Neo::Assets::ImportedVertex& vertex : submesh.vertices)
                {
                    const Vec3 position(
                        vertex.position[0] * node.transform.scale[0],
                        vertex.position[1] * node.transform.scale[1],
                        vertex.position[2] * node.transform.scale[2]);
                    Float3 storedPosition{};
                    position.StoreFloat3(&storedPosition);
                    meshSettings.mTriangleVertices.push_back(storedPosition);
                }

                meshSettings.mIndexedTriangles.reserve(meshSettings.mIndexedTriangles.size() + submesh.indices.size() / 3);
                for (std::size_t triangle = 0; triangle + 2 < submesh.indices.size(); triangle += 3)
                {
                    meshSettings.mIndexedTriangles.emplace_back(
                        baseVertex + submesh.indices[triangle + 0],
                        baseVertex + submesh.indices[triangle + 1],
                        baseVertex + submesh.indices[triangle + 2],
                        0);
                }
            }

            if (meshSettings.mTriangleVertices.empty() || meshSettings.mIndexedTriangles.empty())
            {
                return {};
            }

            meshSettings.mBuildQuality = MeshShapeSettings::EBuildQuality::FavorBuildSpeed;
            ShapeSettings::ShapeResult result = meshSettings.Create();
            return result.HasError() ? ShapeRefC{} : result.Get();
        }

        static ShapeRefC CreateSceneBodyShape(
            const std::filesystem::path& contentRoot,
            const SceneNodeState& node,
            const MeshCollisionSettings& meshCollision)
        {
            if (node.kind == SceneNodeKind::StaticMesh && !node.assetPath.empty())
            {
                if (meshCollision.mode == MeshCollisionMode::None && !node.physics.simulate)
                {
                    return {};
                }

                const std::filesystem::path meshPath = ResolveRuntimeMeshPath(contentRoot, node.assetPath);
                if (meshCollision.mode == MeshCollisionMode::ComplexMesh && !node.physics.simulate)
                {
                    ShapeRefC complexShape = CreateStaticMeshComplexShape(meshPath, node);
                    if (complexShape != nullptr)
                    {
                        return complexShape;
                    }
                }

                return CreateStaticMeshBoxShape(meshPath, node, meshCollision);
            }

            return CreateBoxShapeRef(Vec3(
                std::max(0.025f, std::abs(node.transform.scale[0]) * 0.5f),
                std::max(0.025f, std::abs(node.transform.scale[1]) * 0.5f),
                std::max(0.025f, std::abs(node.transform.scale[2]) * 0.5f)));
        }

        BPLayerInterfaceImpl broadPhaseLayerInterface_;
        ObjectVsBroadPhaseLayerFilterImpl objectVsBroadPhaseLayerFilter_;
        ObjectLayerPairFilterImpl objectLayerPairFilter_;
        PhysicsSystem physicsSystem_;
        std::unique_ptr<TempAllocatorImpl> tempAllocator_;
        std::unique_ptr<JobSystemThreadPool> jobSystem_;
        bool initialized_ = false;
        bool factoryCreated_ = false;
        bool typesRegistered_ = false;
        std::unordered_map<entt::id_type, BodyID> sceneBodies_{};
        std::vector<entt::entity> sceneBodyEntities_{};
        float accumulator_ = 0.0f;
        int substepsThisFrame_ = 0;
    };

