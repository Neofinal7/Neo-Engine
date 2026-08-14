#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif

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

    class EngineJoltJobSystem final : public JPH::JobSystem
    {
        using JoltJob = JPH::JobSystem::Job;
        using JoltJobHandle = JPH::JobSystem::JobHandle;
        using JoltBarrier = JPH::JobSystem::Barrier;

        // Jolt's stock JobSystemWithBarrier executes ready jobs directly on
        // the thread waiting on a barrier. That bypasses the engine physics
        // lane accounting. This barrier only waits; every Jolt job remains
        // owned and executed by the engine JobSystem physics lane.
        class EngineJoltBarrier final : public JoltBarrier
        {
        public:
            ~EngineJoltBarrier() override = default;

            void AddJob(const JoltJobHandle& inJob) override
            {
                JoltJob* job = inJob.GetPtr();
                if (job == nullptr || !job->SetBarrier(this))
                {
                    return;
                }

                job->AddRef();
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    jobs_.push_back(job);
                }
                cv_.notify_all();
            }

            void AddJobs(const JoltJobHandle* inHandles, uint inNumHandles) override
            {
                if (inHandles == nullptr)
                {
                    return;
                }

                for (uint index = 0; index < inNumHandles; ++index)
                {
                    AddJob(inHandles[index]);
                }
            }

            void Wait()
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [this]()
                    {
                        return std::all_of(jobs_.begin(), jobs_.end(), [](JoltJob* job)
                            {
                                return job == nullptr || job->IsDone();
                            });
                    });

                for (JoltJob* job : jobs_)
                {
                    if (job != nullptr)
                    {
                        job->Release();
                    }
                }
                jobs_.clear();
            }

        protected:
            void OnJobFinished(JoltJob* /*inJob*/) override
            {
                // Hold the barrier lock until the callback returns. This
                // prevents Wait/DestroyBarrier from deleting the barrier
                // while a worker is still inside this callback.
                std::lock_guard<std::mutex> lock(mutex_);
                cv_.notify_all();
            }

        private:
            std::mutex mutex_{};
            std::condition_variable cv_{};
            std::vector<JoltJob*> jobs_{};
        };

    public:
        ~EngineJoltJobSystem() override
        {
            for (EngineJoltJob* job : pooledJobs_)
            {
                delete job;
            }
        }

        void Initialize(Neo::Core::JobSystem& engineJobSystem, uint maxBarriers)
        {
            engineJobSystem_ = &engineJobSystem;
            maxConcurrency_ = std::max(1, static_cast<int>(engineJobSystem.PhysicsConcurrencyLimit()));
            maxBarriers_ = std::max(1u, maxBarriers);
            NEO_LOG_INFOF(
                "Physics",
                "Jolt job bridge initialized. MaxConcurrency=%d MaxBarriers=%u Lane=Physics BarrierExecution=EngineJobSystem.",
                maxConcurrency_,
                maxBarriers);
        }

        int GetMaxConcurrency() const override
        {
            return engineJobSystem_ != nullptr
                ? std::max(1, static_cast<int>(engineJobSystem_->PhysicsConcurrencyLimit()))
                : maxConcurrency_;
        }

        JPH::JobSystem::Barrier* CreateBarrier() override
        {
            const std::uint32_t activeBarriers = activeBarriers_.fetch_add(1, std::memory_order_acq_rel);
            if (activeBarriers >= maxBarriers_)
            {
                activeBarriers_.fetch_sub(1, std::memory_order_acq_rel);
                return nullptr;
            }

            return new EngineJoltBarrier();
        }

        void DestroyBarrier(JPH::JobSystem::Barrier* inBarrier) override
        {
            if (inBarrier == nullptr)
            {
                return;
            }

            auto* barrier = static_cast<EngineJoltBarrier*>(inBarrier);
            barrier->Wait();
            delete barrier;
            activeBarriers_.fetch_sub(1, std::memory_order_acq_rel);
        }

        void WaitForJobs(JPH::JobSystem::Barrier* inBarrier) override
        {
            if (inBarrier != nullptr)
            {
                static_cast<EngineJoltBarrier*>(inBarrier)->Wait();
            }
        }

        JobHandle CreateJob(const char* inName, ColorArg inColor, const JobFunction& inJobFunction, uint32 inNumDependencies) override
        {
            EngineJoltJob* job = AcquireJob(inName, inColor, inJobFunction, inNumDependencies);
            JobHandle handle(job);
            if (inNumDependencies == 0)
            {
                QueueJob(job);
            }
            return handle;
        }

    protected:
        void QueueJob(Job* inJob) override
        {
            QueueJobs(&inJob, 1);
        }

        void QueueJobs(Job** inJobs, uint inNumJobs) override
        {
            if (engineJobSystem_ == nullptr || inJobs == nullptr || inNumJobs == 0)
            {
                return;
            }

            for (uint index = 0; index < inNumJobs; ++index)
            {
                Job* job = inJobs[index];
                if (job == nullptr)
                {
                    continue;
                }

                job->AddRef();
                const bool queued = engineJobSystem_->EnqueuePhysics([job]()
                {
                    try
                    {
                        job->Execute();
                    }
                    catch (...)
                    {
                        NEO_LOG_ERROR("Physics", "Jolt job threw an exception.");
                        job->Release();
                        throw;
                    }
                    job->Release();
                });
                if (!queued)
                {
                    NEO_LOG_ERROR("Physics", "Failed to queue a Jolt job because the engine JobSystem is stopping.");
                    job->Release();
                }
            }
        }

        void FreeJob(Job* inJob) override
        {
            if (inJob == nullptr)
            {
                return;
            }

            std::lock_guard<std::mutex> lock(jobPoolMutex_);
            pooledJobs_.push_back(static_cast<EngineJoltJob*>(inJob));
        }

    private:
        class EngineJoltJob final : public Job
        {
        public:
            EngineJoltJob(const char* inName, ColorArg inColor, JobSystem* inJobSystem, const JobFunction& inJobFunction, uint32 inNumDependencies)
                : Job(inName, inColor, inJobSystem, inJobFunction, inNumDependencies)
            {
            }
        };

        EngineJoltJob* AcquireJob(
            const char* inName,
            ColorArg inColor,
            const JobFunction& inJobFunction,
            uint32 inNumDependencies)
        {
            std::lock_guard<std::mutex> lock(jobPoolMutex_);
            if (pooledJobs_.empty())
            {
                return new EngineJoltJob(inName, inColor, this, inJobFunction, inNumDependencies);
            }

            EngineJoltJob* job = pooledJobs_.back();
            pooledJobs_.pop_back();
            job->~EngineJoltJob();
            return new (job) EngineJoltJob(inName, inColor, this, inJobFunction, inNumDependencies);
        }

        Neo::Core::JobSystem* engineJobSystem_ = nullptr;
        int maxConcurrency_ = 1;
        std::uint32_t maxBarriers_ = 1;
        std::atomic<std::uint32_t> activeBarriers_ = 0;
        std::mutex jobPoolMutex_{};
        std::vector<EngineJoltJob*> pooledJobs_{};
    };

    class PhysicsWorld
    {
        struct PhysicsPose
        {
            RVec3 position = RVec3::sZero();
            Quat rotation = Quat::sIdentity();
            bool keepUpright = false;
            bool valid = false;
        };

    public:
        struct FrameStats
        {
            double stepMilliseconds = 0.0;
            std::uint32_t bodyCount = 0;
            std::uint32_t substeps = 0;
            bool active = false;
        };

        void SetJobSystem(Neo::Core::JobSystem* jobSystem)
        {
            if (initialized_)
            {
                return;
            }

            engineJobSystem_ = jobSystem;
            NEO_LOG_DEBUG("Physics", engineJobSystem_ != nullptr ? "Physics connected to the engine JobSystem." : "Physics configured without an engine JobSystem.");
        }

        void Initialize()
        {
            if (initialized_)
            {
                NEO_LOG_DEBUG("Physics", "Initialize called on an already initialized physics world.");
                return;
            }

            NEO_LOG_INFO("Physics", "Initializing Jolt physics world.");

            RegisterDefaultAllocator();
            Trace = TraceImpl;
#ifdef JPH_ENABLE_ASSERTS
            AssertFailed = AssertFailedImpl;
#endif

            Factory::sInstance = new Factory();
            factoryCreated_ = true;
            RegisterTypes();
            typesRegistered_ = true;

            // A fixed 10 MiB allocator is enough for small scenes but can
            // exhaust during a broad-phase/update pass when a large pooled
            // physics scene is loaded. Keep a sizeable fast path and let
            // Jolt fall back to aligned heap allocations instead of aborting
            // the whole process on a transient peak.
            constexpr uint kPhysicsTempAllocatorBytes = 32u * 1024u * 1024u;
            tempAllocator_ = std::make_unique<TempAllocatorImplWithMallocFallback>(kPhysicsTempAllocatorBytes);
            if (engineJobSystem_ != nullptr && engineJobSystem_->WorkerCount() > 0)
            {
                sharedJobSystem_ = std::make_unique<EngineJoltJobSystem>();
                sharedJobSystem_->Initialize(*engineJobSystem_, cMaxPhysicsBarriers);
                physicsJobSystem_ = sharedJobSystem_.get();
            }
            else
            {
                NEO_LOG_INFOF("Physics", "Using Jolt's fallback thread pool with %u thread(s).", GetPhysicsThreadCount());
                fallbackJobSystem_ = std::make_unique<JobSystemThreadPool>(
                    cMaxPhysicsJobs,
                    cMaxPhysicsBarriers,
                    static_cast<int>(GetPhysicsThreadCount()));
                physicsJobSystem_ = fallbackJobSystem_.get();
            }

            physicsSystem_.Init(
                kPhysicsMaxBodies,
                kPhysicsBodyMutexes,
                kPhysicsMaxBodyPairs,
                kPhysicsMaxContactConstraints,
                broadPhaseLayerInterface_,
                objectVsBroadPhaseLayerFilter_,
                objectLayerPairFilter_);

            // A resting rigid body benefits from a few more position corrections than
            // Jolt's general-purpose default. Keep velocity iterations at the normal
            // default while making stacked/contacting objects settle more decisively.
            PhysicsSettings physicsSettings = physicsSystem_.GetPhysicsSettings();
            physicsSettings.mNumPositionSteps = std::max<uint>(physicsSettings.mNumPositionSteps, 4u);
            if (engineJobSystem_ != nullptr && engineJobSystem_->WorkerCount() > 0)
            {
                sharedJobSystem_ = std::make_unique<EngineJoltJobSystem>();
                sharedJobSystem_->Initialize(*engineJobSystem_, cMaxPhysicsBarriers);
                physicsJobSystem_ = sharedJobSystem_.get();
            }
            else
            {
                NEO_LOG_INFOF("Physics", "Using Jolt's fallback thread pool with %u thread(s).", GetPhysicsThreadCount());
                fallbackJobSystem_ = std::make_unique<JobSystemThreadPool>(
                    cMaxPhysicsJobs,
                    cMaxPhysicsBarriers,
                    static_cast<int>(GetPhysicsThreadCount()));
                physicsJobSystem_ = fallbackJobSystem_.get();
            }

            physicsSystem_.SetPhysicsSettings(physicsSettings);

            physicsSystem_.OptimizeBroadPhase();
            initialized_ = true;
            NEO_LOG_INFOF(
                "Physics",
                "Jolt physics initialized. MaxBodies=%u MaxBodyPairs=%u MaxContacts=%u.",
                kPhysicsMaxBodies,
                kPhysicsMaxBodyPairs,
                kPhysicsMaxContactConstraints);
        }

        void Shutdown()
        {
            const bool needsCleanup = initialized_ || factoryCreated_ || typesRegistered_ || !sceneBodyRecords_.empty();
            if (!needsCleanup)
            {
                return;
            }

            NEO_LOG_INFOF("Physics", "Shutting down physics world. SceneBodies=%zu.", sceneBodyRecords_.size());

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

            physicsJobSystem_ = nullptr;
            sharedJobSystem_.reset();
            fallbackJobSystem_.reset();
            initialized_ = false;
            frameStats_ = {};
            NEO_LOG_INFO("Physics", "Physics world stopped.");
        }

        void Step(float deltaSeconds)
        {
            if (!initialized_)
            {
                frameStats_ = {};
                return;
            }

            if (!std::isfinite(deltaSeconds) || deltaSeconds <= 0.0f)
            {
                NEO_LOG_WARNINGF("Physics", "Ignoring invalid physics delta time: %f.", deltaSeconds);
                frameStats_.stepMilliseconds = 0.0;
                frameStats_.bodyCount = static_cast<std::uint32_t>(sceneBodyRecords_.size());
                frameStats_.substeps = 0;
                frameStats_.active = false;
                return;
            }

            const auto stepStart = std::chrono::steady_clock::now();
            const float maxAcc = kPhysicsFixedDelta * static_cast<float>(kPhysicsMaxSubsteps);
            const float clampedDelta = std::min(deltaSeconds, 0.25f);
            accumulator_ = std::min(accumulator_ + clampedDelta, maxAcc);
            substepsThisFrame_ = 0;

            while (accumulator_ >= kPhysicsFixedDelta && substepsThisFrame_ < kPhysicsMaxSubsteps)
            {
                std::swap(previousSceneBodyPoses_, currentSceneBodyPoses_);
                physicsSystem_.Update(kPhysicsFixedDelta, 1, tempAllocator_.get(), physicsJobSystem_);
                CaptureSceneBodyPoses(currentSceneBodyPoses_);
                accumulator_ -= kPhysicsFixedDelta;
                ++substepsThisFrame_;
            }

            const auto stepEnd = std::chrono::steady_clock::now();
            const double durationMs = std::chrono::duration<double, std::milli>(stepEnd - stepStart).count();
            if (substepsThisFrame_ > 0)
            {
                frameStats_.stepMilliseconds = durationMs;
                frameStats_.substeps = static_cast<std::uint32_t>(substepsThisFrame_);
            }
            frameStats_.bodyCount = static_cast<std::uint32_t>(sceneBodyRecords_.size());
            frameStats_.active = true;
        }

        void MarkFrameInactive()
        {
            frameStats_.stepMilliseconds = 0.0;
            frameStats_.bodyCount = static_cast<std::uint32_t>(sceneBodyRecords_.size());
            frameStats_.substeps = 0;
            frameStats_.active = false;
        }

        const FrameStats& GetFrameStats() const noexcept
        {
            return frameStats_;
        }

        void RebuildSceneBodies(
            const entt::registry& sceneRegistry,
            const std::filesystem::path& contentRoot,
            const std::unordered_map<std::string, MeshCollisionSettings>& meshCollisionSettings)
        {
            if (!initialized_)
            {
                NEO_LOG_DEBUG("Physics", "Scene body rebuild skipped because physics is not initialized.");
                return;
            }

            NEO_LOG_DEBUG("Physics", "Rebuilding scene physics bodies.");
            ClearSceneBodies();

            struct PreparedSceneBody
            {
                entt::entity entity = entt::null;
                ShapeRefC shape{};
                TransformState transform{};
                PhysicsState physics{};
                ObjectLayer objectLayer = PhysicsLayers::NON_MOVING;
                bool dynamicBody = false;
                bool valid = false;
            };

            std::vector<entt::entity> candidateEntities;
            std::vector<SceneNodeState> candidateNodes;
            std::vector<MeshCollisionSettings> candidateMeshCollision;
            std::vector<std::filesystem::path> candidateMeshPaths;

            ForEachSceneNode(sceneRegistry, [&](const entt::entity entity, const SceneNodeState& node, const int)
            {
                const MeshCollisionSettings meshCollision = MeshCollisionSettingsForNode(node, meshCollisionSettings);
                const bool hasStaticMeshCollision = node.kind == SceneNodeKind::StaticMesh
                    && !node.assetPath.empty()
                    && meshCollision.mode != MeshCollisionMode::None;
                const bool hasPrimitiveCubeCollision = node.kind == SceneNodeKind::StaticBox;
                const bool hasSimulatedBody = IsPhysicsConfigurableNodeKind(node.kind) && node.physics.simulate;
                if (!hasSimulatedBody && !hasStaticMeshCollision && !hasPrimitiveCubeCollision)
                {
                    return;
                }

                candidateEntities.push_back(entity);
                candidateNodes.push_back(node);
                candidateMeshCollision.push_back(meshCollision);
                candidateMeshPaths.push_back(node.kind == SceneNodeKind::StaticMesh
                    ? ResolveRuntimeMeshPath(contentRoot, node.assetPath)
                    : std::filesystem::path{});
            });

            std::vector<std::filesystem::path> uniqueCollisionMeshPaths;
            uniqueCollisionMeshPaths.reserve(candidateMeshPaths.size());
            std::unordered_set<std::string> seenCollisionMeshKeys;
            for (const std::filesystem::path& meshPath : candidateMeshPaths)
            {
                if (meshPath.empty())
                {
                    continue;
                }

                const std::string key = NormalizeCollisionMeshKey(meshPath);
                if (seenCollisionMeshKeys.insert(key).second)
                {
                    uniqueCollisionMeshPaths.push_back(meshPath);
                }
            }
            PrepareCollisionMeshes(uniqueCollisionMeshPaths);

            std::vector<PreparedSceneBody> preparedBodies(candidateEntities.size());
            RunPhysicsParallelFor(candidateEntities.size(), 32, [&](std::size_t index)
            {
                SceneNodeState safeNode = candidateNodes[index];
                SanitizeSceneNodeState(safeNode);
                const SceneNodeState& node = safeNode;
                const MeshCollisionSettings& meshCollision = candidateMeshCollision[index];
                const std::filesystem::path& meshPath = candidateMeshPaths[index];
                const bool dynamicBody = IsPhysicsConfigurableNodeKind(node.kind) && node.physics.simulate;
                ObjectLayer objectLayer = dynamicBody ? PhysicsLayers::MOVING : PhysicsLayers::NON_MOVING;
                if (node.kind == SceneNodeKind::StaticMesh
                    && dynamicBody
                    && meshCollision.mode == MeshCollisionMode::None)
                {
                    objectLayer = PhysicsLayers::NO_COLLISION;
                }

                const CollisionMeshCacheEntry* collisionMesh = meshPath.empty() ? nullptr : FindCollisionMeshCacheEntry(meshPath);
                ShapeRefC bodyShape{};
                try
                {
                    bodyShape = CreateSceneBodyShape(node, meshCollision, meshPath, collisionMesh);
                }
                catch (...)
                {
                    return;
                }
                if (bodyShape == nullptr)
                {
                    return;
                }

                PreparedSceneBody& prepared = preparedBodies[index];
                prepared.entity = candidateEntities[index];
                prepared.shape = bodyShape;
                prepared.transform = node.transform;
                prepared.physics = node.physics;
                prepared.objectLayer = objectLayer;
                prepared.dynamicBody = dynamicBody;
                prepared.valid = true;
            });

            BodyInterface& bodyInterface = physicsSystem_.GetBodyInterface();
            sceneBodyRecords_.clear();
            sceneBodyRecords_.reserve(preparedBodies.size());
            sceneBodyLookup_.clear();
            sceneBodyLookup_.reserve(preparedBodies.size());

            for (std::size_t preparedIndex = 0; preparedIndex < preparedBodies.size(); ++preparedIndex)
            {
                const PreparedSceneBody& prepared = preparedBodies[preparedIndex];
                if (!prepared.valid || prepared.entity == entt::null || prepared.shape == nullptr)
                {
                    continue;
                }

                std::array<float, 3> initialRotation = prepared.transform.rotation;
                if (prepared.dynamicBody && prepared.physics.keepUpright)
                {
                    initialRotation[0] = 0.0f;
                    initialRotation[2] = 0.0f;
                }

                BodyCreationSettings bodySettings(
                    prepared.shape,
                    RVec3(prepared.transform.position[0], prepared.transform.position[1], prepared.transform.position[2]),
                    ToPhysicsRotation(initialRotation),
                    prepared.dynamicBody ? EMotionType::Dynamic : EMotionType::Static,
                    prepared.objectLayer);

                const auto clampFinite = [](float value, float fallback, float minimum, float maximum)
                {
                    return std::isfinite(value) ? std::clamp(value, minimum, maximum) : fallback;
                };
                bodySettings.mFriction = clampFinite(prepared.physics.friction, 0.45f, 0.0f, 4.0f);
                bodySettings.mRestitution = clampFinite(prepared.physics.restitution, 0.05f, 0.0f, 1.0f);
                bodySettings.mEnhancedInternalEdgeRemoval = prepared.objectLayer == PhysicsLayers::NON_MOVING
                    && prepared.shape->GetType() == EShapeType::Mesh;
                if (prepared.dynamicBody)
                {
                    bodySettings.mAllowedDOFs = AllowedDOFsForPhysics(prepared.physics);
                    bodySettings.mAllowSleeping = prepared.physics.allowSleeping;
                    bodySettings.mMotionQuality = MotionQualityForPhysics(prepared.physics);
                    bodySettings.mGravityFactor = clampFinite(prepared.physics.gravityFactor, 1.0f, 0.0f, 4.0f);
                    bodySettings.mMaxLinearVelocity = clampFinite(prepared.physics.maxLinearVelocity, 500.0f, 0.0f, 10000.0f);
                    bodySettings.mMaxAngularVelocity = DegreesToRadians(clampFinite(prepared.physics.maxAngularVelocity, 2700.0f, 0.0f, 10000.0f));
                    bodySettings.mNumVelocityStepsOverride = static_cast<uint>(std::clamp(prepared.physics.velocitySolverIterations, 0, 255));
                    bodySettings.mNumPositionStepsOverride = static_cast<uint>(std::clamp(prepared.physics.positionSolverIterations, 0, 255));
                    bodySettings.mLinearDamping = clampFinite(prepared.physics.linearDamping, 0.05f, 0.0f, 100.0f);
                    bodySettings.mAngularDamping = clampFinite(prepared.physics.angularDamping, 0.05f, 0.0f, 100.0f);
                    bodySettings.mOverrideMassProperties = EOverrideMassProperties::CalculateInertia;
                    bodySettings.mMassPropertiesOverride.mMass = clampFinite(prepared.physics.mass, 1.0f, 0.001f, 1000000.0f);
                }

                const BodyID bodyId = bodyInterface.CreateAndAddBody(
                    bodySettings,
                    prepared.dynamicBody ? EActivation::Activate : EActivation::DontActivate);
                if (bodyId.IsInvalid())
                {
                    continue;
                }

                if (prepared.dynamicBody)
                {
                    bodyInterface.SetLinearAndAngularVelocity(bodyId, Vec3::sZero(), Vec3::sZero());
                }
                const entt::id_type bodyKey = entt::to_integral(prepared.entity);
                const std::uint32_t bodyIndex = static_cast<std::uint32_t>(sceneBodyRecords_.size());
                PhysicsBodyRecord record{};
                record.entityId = bodyKey;
                record.entity = prepared.entity;
                record.bodyId = bodyId;
                record.keepUpright = prepared.dynamicBody && prepared.physics.keepUpright;
                sceneBodyRecords_.push_back(record);
                sceneBodyLookup_[bodyKey] = bodyIndex;
            }

            physicsSystem_.OptimizeBroadPhase();
            CaptureSceneBodyPoses(currentSceneBodyPoses_);
            previousSceneBodyPoses_ = currentSceneBodyPoses_;
            accumulator_ = 0.0f;
            substepsThisFrame_ = 0;
            frameStats_.bodyCount = static_cast<std::uint32_t>(sceneBodyRecords_.size());
            frameStats_.substeps = 0;
            NEO_LOG_INFOF("Physics", "Scene physics rebuild complete. Candidates=%zu Bodies=%zu CollisionMeshes=%zu.", candidateEntities.size(), sceneBodyRecords_.size(), uniqueCollisionMeshPaths.size());
        }

        void ClearSceneBodies()
        {
            if (!sceneBodyRecords_.empty())
            {
                NEO_LOG_DEBUGF("Physics", "Clearing %zu scene physics body(ies).", sceneBodyRecords_.size());
            }
            if (!initialized_ || sceneBodyRecords_.empty())
            {
                sceneBodyRecords_.clear();
                sceneBodyLookup_.clear();
                currentSceneBodyPoses_.clear();
                previousSceneBodyPoses_.clear();
                accumulator_ = 0.0f;
                substepsThisFrame_ = 0;
                frameStats_.bodyCount = 0;
                frameStats_.substeps = 0;
                return;
            }

            BodyInterface& bodyInterface = physicsSystem_.GetBodyInterface();
            for (const PhysicsBodyRecord& record : sceneBodyRecords_)
            {
                bodyInterface.RemoveBody(record.bodyId);
                bodyInterface.DestroyBody(record.bodyId);
            }
            sceneBodyRecords_.clear();
            sceneBodyLookup_.clear();
            currentSceneBodyPoses_.clear();
            previousSceneBodyPoses_.clear();
            accumulator_ = 0.0f;
            substepsThisFrame_ = 0;
            frameStats_.bodyCount = 0;
            frameStats_.substeps = 0;
        }

        bool TryGetSceneBodyTransform(entt::entity entity, TransformState& outTransform) const
        {
            if (!initialized_ || entity == entt::null)
            {
                return false;
            }

            const auto it = sceneBodyLookup_.find(entt::to_integral(entity));
            if (it == sceneBodyLookup_.end())
            {
                return false;
            }

            const std::uint32_t bodyIndex = it->second;
            if (bodyIndex >= currentSceneBodyPoses_.size())
            {
                return false;
            }

            const PhysicsPose& currentPose = currentSceneBodyPoses_[bodyIndex];
            if (currentPose.valid)
            {
                PhysicsPose renderPose = currentPose;
                if (bodyIndex < previousSceneBodyPoses_.size() && previousSceneBodyPoses_[bodyIndex].valid)
                {
                    const float alpha = std::clamp(accumulator_ / kPhysicsFixedDelta, 0.0f, 1.0f);
                    const PhysicsPose& previousPose = previousSceneBodyPoses_[bodyIndex];
                    renderPose.position = RVec3(
                        previousPose.position.GetX()
                            + (renderPose.position.GetX() - previousPose.position.GetX()) * alpha,
                        previousPose.position.GetY()
                            + (renderPose.position.GetY() - previousPose.position.GetY()) * alpha,
                        previousPose.position.GetZ()
                            + (renderPose.position.GetZ() - previousPose.position.GetZ()) * alpha);
                    renderPose.rotation = previousPose.rotation.SLERP(renderPose.rotation, alpha);
                }
                return TryConvertBodyPose(renderPose, outTransform);
            }

            PhysicsPose pose;
            if (!TryReadBodyPose(sceneBodyRecords_[bodyIndex].bodyId, pose))
            {
                return false;
            }
            pose.keepUpright = sceneBodyRecords_[bodyIndex].keepUpright;
            return TryConvertBodyPose(pose, outTransform);
        }

        void GatherSceneBodyTransforms(
            const std::vector<entt::entity>& entities,
            std::vector<TransformState>& outTransforms,
            std::vector<std::uint8_t>& outValid) const
        {
            outTransforms.resize(entities.size());
            outValid.resize(entities.size());
            std::fill(outValid.begin(), outValid.end(), 0u);
            if (!initialized_ || entities.empty() || sceneBodyRecords_.empty())
            {
                return;
            }

            const float alpha = std::clamp(accumulator_ / kPhysicsFixedDelta, 0.0f, 1.0f);
            RunPhysicsParallelFor(entities.size(), 128, [&](std::size_t index)
            {
                const entt::entity entity = entities[index];
                if (entity == entt::null)
                {
                    return;
                }

                const auto it = sceneBodyLookup_.find(entt::to_integral(entity));
                if (it == sceneBodyLookup_.end())
                {
                    return;
                }

                const std::uint32_t bodyIndex = it->second;
                if (bodyIndex >= currentSceneBodyPoses_.size())
                {
                    return;
                }

                const PhysicsPose& currentPose = currentSceneBodyPoses_[bodyIndex];
                if (!currentPose.valid)
                {
                    return;
                }

                PhysicsPose renderPose = currentPose;
                if (bodyIndex < previousSceneBodyPoses_.size() && previousSceneBodyPoses_[bodyIndex].valid)
                {
                    const PhysicsPose& previousPose = previousSceneBodyPoses_[bodyIndex];
                    renderPose.position = RVec3(
                        previousPose.position.GetX()
                            + (renderPose.position.GetX() - previousPose.position.GetX()) * alpha,
                        previousPose.position.GetY()
                            + (renderPose.position.GetY() - previousPose.position.GetY()) * alpha,
                        previousPose.position.GetZ()
                            + (renderPose.position.GetZ() - previousPose.position.GetZ()) * alpha);
                    renderPose.rotation = previousPose.rotation.SLERP(renderPose.rotation, alpha);
                }

                if (TryConvertBodyPose(renderPose, outTransforms[index]))
                {
                    outValid[index] = 1u;
                }
            });
        }

        Vec3 GetSceneBodyVelocity(entt::entity entity) const
        {
            if (!initialized_ || entity == entt::null)
            {
                return Vec3::sZero();
            }

            const BodyID* bodyId = FindBodyId(entity);
            return bodyId != nullptr ? physicsSystem_.GetBodyInterface().GetLinearVelocity(*bodyId) : Vec3::sZero();
        }

        void SetSceneBodyTransform(entt::entity entity, const TransformState& transform)
        {
            if (!initialized_ || entity == entt::null)
            {
                return;
            }

            const BodyID* bodyId = FindBodyId(entity);
            if (bodyId == nullptr)
            {
                return;
            }

            const auto sanitizePosition = [](float value)
            {
                return std::isfinite(value) ? std::clamp(value, -1000000.0f, 1000000.0f) : 0.0f;
            };
            const auto sanitizeRotation = [](float value)
            {
                return std::isfinite(value) ? NormalizeDegrees(value) : 0.0f;
            };
            const std::array<float, 3> safePosition
            {
                sanitizePosition(transform.position[0]),
                sanitizePosition(transform.position[1]),
                sanitizePosition(transform.position[2])
            };
            const std::array<float, 3> safeRotation
            {
                sanitizeRotation(transform.rotation[0]),
                sanitizeRotation(transform.rotation[1]),
                sanitizeRotation(transform.rotation[2])
            };
            std::array<float, 3> physicsRotation = safeRotation;
            if (SceneBodyKeepsUpright(entt::to_integral(entity)))
            {
                physicsRotation[0] = 0.0f;
                physicsRotation[2] = 0.0f;
            }
            BodyInterface& bodyInterface = physicsSystem_.GetBodyInterface();
            bodyInterface.SetPositionAndRotation(
                *bodyId,
                RVec3(safePosition[0], safePosition[1], safePosition[2]),
                ToPhysicsRotation(physicsRotation),
                EActivation::Activate);
            bodyInterface.SetLinearAndAngularVelocity(*bodyId, Vec3::sZero(), Vec3::sZero());

            PhysicsPose pose;
            pose.position = RVec3(safePosition[0], safePosition[1], safePosition[2]);
            pose.rotation = ToPhysicsRotation(physicsRotation);
            pose.keepUpright = SceneBodyKeepsUpright(entt::to_integral(entity));
            pose.valid = true;
            const auto it = sceneBodyLookup_.find(entt::to_integral(entity));
            if (it != sceneBodyLookup_.end())
            {
                const std::uint32_t bodyIndex = it->second;
                if (bodyIndex < currentSceneBodyPoses_.size())
                {
                    currentSceneBodyPoses_[bodyIndex] = pose;
                }
                if (bodyIndex < previousSceneBodyPoses_.size())
                {
                    previousSceneBodyPoses_[bodyIndex] = pose;
                }
            }
        }

        void SetSceneBodyVelocity(entt::entity entity, const Vec3& linearVelocity, const Vec3& angularVelocity)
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
            bodyInterface.SetLinearAndAngularVelocity(*bodyId, linearVelocity, angularVelocity);
            bodyInterface.ActivateBody(*bodyId);
        }

        void DeactivateSceneBody(entt::entity entity)
        {
            if (!initialized_)
            {
                return;
            }

            const BodyID* bodyId = FindBodyId(entity);
            if (bodyId != nullptr)
            {
                physicsSystem_.GetBodyInterface().DeactivateBody(*bodyId);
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

            const auto clampFinite = [](float value, float fallback, float minimum, float maximum)
            {
                return std::isfinite(value) ? std::clamp(value, minimum, maximum) : fallback;
            };
            const float friction = clampFinite(physics.friction, 0.45f, 0.0f, 4.0f);
            const float restitution = clampFinite(physics.restitution, 0.05f, 0.0f, 1.0f);
            const float linearDamping = clampFinite(physics.linearDamping, 0.05f, 0.0f, 100.0f);
            const float angularDamping = clampFinite(physics.angularDamping, 0.05f, 0.0f, 100.0f);
            const float mass = clampFinite(physics.mass, 1.0f, 0.001f, 1000000.0f);
            const float gravityFactor = clampFinite(physics.gravityFactor, 1.0f, 0.0f, 4.0f);
            const float maxLinearVelocity = clampFinite(physics.maxLinearVelocity, 500.0f, 0.0f, 10000.0f);
            const float maxAngularVelocity = DegreesToRadians(clampFinite(physics.maxAngularVelocity, 2700.0f, 0.0f, 10000.0f));
            const uint velocitySolverIterations = static_cast<uint>(std::clamp(physics.velocitySolverIterations, 0, 255));
            const uint positionSolverIterations = static_cast<uint>(std::clamp(physics.positionSolverIterations, 0, 255));
            BodyInterface& bodyInterface = physicsSystem_.GetBodyInterface();
            bodyInterface.SetFriction(*bodyId, friction);
            bodyInterface.SetRestitution(*bodyId, restitution);

            const bool dynamicBody = bodyInterface.GetMotionType(*bodyId) == EMotionType::Dynamic;
            if (dynamicBody)
            {
                bodyInterface.SetMotionQuality(*bodyId, MotionQualityForPhysics(physics));
                bodyInterface.SetGravityFactor(*bodyId, gravityFactor);
                bodyInterface.SetMaxLinearVelocity(*bodyId, maxLinearVelocity);
                bodyInterface.SetMaxAngularVelocity(*bodyId, maxAngularVelocity);
            }

            BodyLockWrite lock(physicsSystem_.GetBodyLockInterface(), *bodyId);
            if (lock.Succeeded())
            {
                Body& lockedBody = lock.GetBody();
                MotionProperties* motion = lockedBody.GetMotionPropertiesUnchecked();
                if (motion != nullptr)
                {
                    lockedBody.SetAllowSleeping(physics.allowSleeping);
                    motion->SetMassProperties(AllowedDOFsForPhysics(physics), lockedBody.GetShape()->GetMassProperties());
                    motion->SetLinearDamping(linearDamping);
                    motion->SetAngularDamping(angularDamping);
                    motion->SetNumVelocityStepsOverride(velocitySolverIterations);
                    motion->SetNumPositionStepsOverride(positionSolverIterations);
                    motion->ScaleToMass(mass);
                }
            }

            bodyInterface.ActivateBody(*bodyId);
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

        static EAllowedDOFs AllowedDOFsForPhysics(const PhysicsState& physics)
        {
            return physics.keepUpright
                ? (EAllowedDOFs::TranslationX | EAllowedDOFs::TranslationY | EAllowedDOFs::TranslationZ | EAllowedDOFs::RotationY)
                : EAllowedDOFs::All;
        }

        static EMotionQuality MotionQualityForPhysics(const PhysicsState& physics)
        {
            return physics.motionQuality == PhysicsMotionQuality::Precise
                ? EMotionQuality::LinearCast
                : EMotionQuality::Discrete;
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
            if (entity == entt::null)
            {
                return nullptr;
            }
            const auto it = sceneBodyLookup_.find(entt::to_integral(entity));
            return it != sceneBodyLookup_.end() ? &sceneBodyRecords_[it->second].bodyId : nullptr;
        }

        template <typename Fn>
        void RunPhysicsParallelFor(std::size_t itemCount, std::size_t minParallelItems, Fn&& fn) const
        {
            if (itemCount == 0)
            {
                return;
            }

            const std::uint32_t workerCount = engineJobSystem_ != nullptr ? engineJobSystem_->WorkerCount() : 0;
            constexpr std::size_t kMinimumGrainSize = 64;
            const std::size_t workerWorkThreshold = workerCount > 0
                && static_cast<std::size_t>(workerCount) <= std::numeric_limits<std::size_t>::max() / kMinimumGrainSize
                ? static_cast<std::size_t>(workerCount) * kMinimumGrainSize
                : std::numeric_limits<std::size_t>::max();
            if (engineJobSystem_ == nullptr || workerCount == 0 || itemCount < std::max(minParallelItems, workerWorkThreshold))
            {
                for (std::size_t index = 0; index < itemCount; ++index)
                {
                    fn(index);
                }
                return;
            }

            const std::size_t targetJobCount = std::min<std::size_t>(
                static_cast<std::size_t>(workerCount),
                std::max<std::size_t>(1, itemCount / kMinimumGrainSize));
            const std::size_t grainSize = std::max<std::size_t>(
                kMinimumGrainSize,
                itemCount / targetJobCount + (itemCount % targetJobCount != 0 ? 1u : 0u));
            engineJobSystem_->ParallelFor(0, itemCount, grainSize, std::forward<Fn>(fn));
        }

        void CaptureSceneBodyPoses(std::vector<PhysicsPose>& outPoses) const
        {
            outPoses.resize(sceneBodyRecords_.size());
            RunPhysicsParallelFor(sceneBodyRecords_.size(), 128, [&](std::size_t index)
            {
                const PhysicsBodyRecord& record = sceneBodyRecords_[index];
                PhysicsPose pose;
                if (TryReadBodyPose(record.bodyId, pose))
                {
                    pose.keepUpright = record.keepUpright;
                    outPoses[index] = pose;
                }
                else
                {
                    outPoses[index] = {};
                }
            });
        }

        bool TryReadBodyPose(const BodyID& bodyId, PhysicsPose& outPose) const
        {
            BodyLockRead lock(physicsSystem_.GetBodyLockInterface(), bodyId);
            if (!lock.Succeeded())
            {
                return false;
            }

            const Body& body = lock.GetBody();
            const RVec3 position = body.GetPosition();
            const Quat rotation = body.GetRotation();
            if (!std::isfinite(static_cast<float>(position.GetX()))
                || !std::isfinite(static_cast<float>(position.GetY()))
                || !std::isfinite(static_cast<float>(position.GetZ()))
                || !std::isfinite(rotation.GetX())
                || !std::isfinite(rotation.GetY())
                || !std::isfinite(rotation.GetZ())
                || !std::isfinite(rotation.GetW()))
            {
                return false;
            }
            outPose.position = position;
            outPose.rotation = rotation;
            outPose.valid = true;
            return true;
        }

        bool TryConvertBodyPose(const PhysicsPose& pose, TransformState& outTransform) const
        {
            if (!pose.valid)
            {
                return false;
            }

            Vec3 rotationRadians = pose.rotation.GetEulerAngles();
            if (pose.keepUpright)
            {
                // The body is constrained to world-space Y rotation. Apply the same
                // rule to the display pose so solver noise cannot make a cube appear
                // to wobble while it is resting on a surface.
                rotationRadians = Vec3(0.0f, rotationRadians.GetY(), 0.0f);
            }
            const float positionX = static_cast<float>(pose.position.GetX());
            const float positionY = static_cast<float>(pose.position.GetY());
            const float positionZ = static_cast<float>(pose.position.GetZ());
            const float rotationX = RadiansToDegrees(rotationRadians.GetX());
            const float rotationY = RadiansToDegrees(rotationRadians.GetY());
            const float rotationZ = RadiansToDegrees(rotationRadians.GetZ());
            if (!std::isfinite(positionX)
                || !std::isfinite(positionY)
                || !std::isfinite(positionZ)
                || !std::isfinite(rotationX)
                || !std::isfinite(rotationY)
                || !std::isfinite(rotationZ))
            {
                return false;
            }
            outTransform.position = { positionX, positionY, positionZ };
            outTransform.rotation = { rotationX, rotationY, rotationZ };
            return true;
        }

        bool SceneBodyKeepsUpright(entt::id_type bodyKey) const
        {
            const auto it = sceneBodyLookup_.find(bodyKey);
            return it != sceneBodyLookup_.end() && sceneBodyRecords_[it->second].keepUpright;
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

            MeshCollisionSettings settings{};
            const auto it = meshCollisionSettings.find(MeshCollisionKey(node.assetPath));
            if (it != meshCollisionSettings.end())
            {
                settings = it->second;
            }

            settings.mode = static_cast<MeshCollisionMode>(std::clamp(
                static_cast<int>(settings.mode),
                static_cast<int>(MeshCollisionMode::None),
                static_cast<int>(MeshCollisionMode::CustomCapsule)));
            const auto clampFinite = [](float value, float fallback, float minimum, float maximum)
            {
                return std::isfinite(value) ? std::clamp(value, minimum, maximum) : fallback;
            };
            for (float& center : settings.customBoxCenter)
            {
                center = clampFinite(center, 0.0f, -1000000.0f, 1000000.0f);
            }
            for (float& rotation : settings.customShapeRotation)
            {
                rotation = clampFinite(rotation, 0.0f, -1000000.0f, 1000000.0f);
            }
            for (float& extent : settings.customBoxHalfExtent)
            {
                extent = clampFinite(extent, 0.5f, 0.025f, 1000000.0f);
            }
            settings.customSphereRadius = clampFinite(settings.customSphereRadius, 0.5f, 0.025f, 1000000.0f);
            settings.customCapsuleRadius = clampFinite(settings.customCapsuleRadius, 0.35f, 0.025f, 1000000.0f);
            settings.customCapsuleHalfHeight = clampFinite(settings.customCapsuleHalfHeight, 0.75f, 0.0f, 1000000.0f);
            return settings;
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

        struct CollisionMeshSubmeshData
        {
            std::vector<Vec3f> positions{};
            std::vector<std::uint32_t> indices{};
        };

        struct CollisionMeshCacheEntry
        {
            std::filesystem::path absolutePath{};
            std::filesystem::file_time_type lastWriteTime{};
            Bounds3f bounds{};
            std::vector<CollisionMeshSubmeshData> submeshes{};
            std::string error{};
            bool loaded = false;
            bool hasTimestamp = false;
        };

        static std::string NormalizeCollisionMeshKey(const std::filesystem::path& meshPath)
        {
            return ToLowerAsciiCopy(meshPath.lexically_normal().generic_string());
        }

        static CollisionMeshCacheEntry LoadCollisionMeshCacheEntry(const std::filesystem::path& meshPath)
        {
            CollisionMeshCacheEntry entry{};
            entry.absolutePath = meshPath;

            std::error_code ec;
            entry.lastWriteTime = std::filesystem::last_write_time(meshPath, ec);
            if (ec)
            {
                entry.error = "Failed to stat collision mesh: " + meshPath.generic_string();
                return entry;
            }

            entry.hasTimestamp = true;
            Neo::Assets::ImportedModel importedModel;
            std::string errorMessage;
            if (!Neo::Assets::LoadModel(meshPath, importedModel, errorMessage))
            {
                entry.error = errorMessage.empty() ? ("Failed to load collision mesh: " + meshPath.generic_string()) : std::move(errorMessage);
                return entry;
            }

            entry.submeshes.reserve(importedModel.submeshes.size());
            for (const Neo::Assets::ImportedSubmesh& importedSubmesh : importedModel.submeshes)
            {
                if (importedSubmesh.vertices.empty() || importedSubmesh.indices.size() < 3)
                {
                    continue;
                }

                CollisionMeshSubmeshData& submesh = entry.submeshes.emplace_back();
                submesh.positions.reserve(importedSubmesh.vertices.size());
                submesh.indices = importedSubmesh.indices;
                for (const Neo::Assets::ImportedVertex& vertex : importedSubmesh.vertices)
                {
                    const Vec3f position{ vertex.position[0], vertex.position[1], vertex.position[2] };
                    submesh.positions.push_back(position);
                    ExpandBounds(entry.bounds, position);
                }
            }

            entry.loaded = !entry.submeshes.empty();
            if (!entry.loaded && entry.error.empty())
            {
                entry.error = "Collision mesh contains no triangle data: " + meshPath.generic_string();
            }
            return entry;
        }

        const CollisionMeshCacheEntry* FindCollisionMeshCacheEntry(const std::filesystem::path& meshPath) const
        {
            if (meshPath.empty())
            {
                return nullptr;
            }

            const auto it = collisionMeshCache_.find(NormalizeCollisionMeshKey(meshPath));
            return it != collisionMeshCache_.end() ? &it->second : nullptr;
        }

        void PrepareCollisionMeshes(const std::vector<std::filesystem::path>& meshPaths)
        {
            if (meshPaths.empty())
            {
                return;
            }

            struct LoadedCollisionMesh
            {
                std::string key{};
                CollisionMeshCacheEntry entry{};
            };

            std::vector<std::filesystem::path> pendingPaths;
            std::vector<std::string> pendingKeys;
            pendingPaths.reserve(meshPaths.size());
            pendingKeys.reserve(meshPaths.size());
            for (const std::filesystem::path& meshPath : meshPaths)
            {
                if (meshPath.empty())
                {
                    continue;
                }

                const std::string key = NormalizeCollisionMeshKey(meshPath);
                bool upToDate = false;
                if (const auto existing = collisionMeshCache_.find(key); existing != collisionMeshCache_.end() && existing->second.hasTimestamp)
                {
                    std::error_code ec;
                    const std::filesystem::file_time_type currentWriteTime = std::filesystem::last_write_time(meshPath, ec);
                    upToDate = !ec && existing->second.lastWriteTime == currentWriteTime && existing->second.loaded;
                }

                if (upToDate)
                {
                    continue;
                }

                pendingPaths.push_back(meshPath);
                pendingKeys.push_back(key);
            }

            if (pendingPaths.empty())
            {
                return;
            }

            std::vector<LoadedCollisionMesh> loadedMeshes(pendingPaths.size());
            RunPhysicsParallelFor(pendingPaths.size(), 4, [&](std::size_t index)
            {
                loadedMeshes[index].key = pendingKeys[index];
                try
                {
                    loadedMeshes[index].entry = LoadCollisionMeshCacheEntry(pendingPaths[index]);
                }
                catch (const std::exception& exception)
                {
                    loadedMeshes[index].entry.absolutePath = pendingPaths[index];
                    loadedMeshes[index].entry.error = std::string("Failed to prepare collision mesh: ") + exception.what();
                }
                catch (...)
                {
                    loadedMeshes[index].entry.absolutePath = pendingPaths[index];
                    loadedMeshes[index].entry.error = "Failed to prepare collision mesh: unknown error.";
                }
            });

            for (LoadedCollisionMesh& loadedMesh : loadedMeshes)
            {
                collisionMeshCache_[loadedMesh.key] = std::move(loadedMesh.entry);
            }
        }

        static ShapeRefC CreateStaticMeshBoxShape(
            const SceneNodeState& node,
            const MeshCollisionSettings& settings,
            const CollisionMeshCacheEntry* collisionMesh)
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

            const Bounds3f bounds = collisionMesh != nullptr ? collisionMesh->bounds : Bounds3f{};
            return CreateTranslatedBoxShapeRef(ScaledBoxHalfExtent(bounds, node.transform), ScaledBoxCenter(bounds, node.transform));
        }

        static ShapeRefC CreateStaticMeshComplexShape(const SceneNodeState& node, const CollisionMeshCacheEntry* collisionMesh)
        {
            if (collisionMesh == nullptr || !collisionMesh->loaded)
            {
                return {};
            }

            MeshShapeSettings meshSettings;
                for (const CollisionMeshSubmeshData& submesh : collisionMesh->submeshes)
                {
                if (submesh.positions.empty() || submesh.indices.size() < 3)
                {
                    continue;
                }

                if (meshSettings.mTriangleVertices.size() > static_cast<std::size_t>(std::numeric_limits<uint32>::max())
                    || submesh.positions.size() > static_cast<std::size_t>(std::numeric_limits<uint32>::max()) - meshSettings.mTriangleVertices.size())
                {
                    return {};
                }
                const uint32 baseVertex = static_cast<uint32>(meshSettings.mTriangleVertices.size());
                meshSettings.mTriangleVertices.reserve(meshSettings.mTriangleVertices.size() + submesh.positions.size());
                for (const Vec3f& sourcePosition : submesh.positions)
                {
                    const Vec3 position(
                        sourcePosition.x * node.transform.scale[0],
                        sourcePosition.y * node.transform.scale[1],
                        sourcePosition.z * node.transform.scale[2]);
                    Float3 storedPosition{};
                    position.StoreFloat3(&storedPosition);
                    meshSettings.mTriangleVertices.push_back(storedPosition);
                }

                meshSettings.mIndexedTriangles.reserve(meshSettings.mIndexedTriangles.size() + submesh.indices.size() / 3);
                for (std::size_t triangle = 0; triangle + 2 < submesh.indices.size(); triangle += 3)
                {
                    if (submesh.indices[triangle + 0] > std::numeric_limits<uint32>::max() - baseVertex
                        || submesh.indices[triangle + 1] > std::numeric_limits<uint32>::max() - baseVertex
                        || submesh.indices[triangle + 2] > std::numeric_limits<uint32>::max() - baseVertex)
                    {
                        return {};
                    }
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
            const SceneNodeState& node,
            const MeshCollisionSettings& meshCollision,
            const std::filesystem::path& meshPath,
            const CollisionMeshCacheEntry* collisionMesh)
        {
            if (node.kind == SceneNodeKind::StaticMesh && !node.assetPath.empty())
            {
                if (meshCollision.mode == MeshCollisionMode::None && !node.physics.simulate)
                {
                    return {};
                }

                if (meshCollision.mode == MeshCollisionMode::ComplexMesh && !node.physics.simulate)
                {
                    ShapeRefC complexShape = CreateStaticMeshComplexShape(node, collisionMesh);
                    if (complexShape != nullptr)
                    {
                        return complexShape;
                    }
                }

                return CreateStaticMeshBoxShape(node, meshCollision, collisionMesh);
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
        std::unique_ptr<TempAllocatorImplWithMallocFallback> tempAllocator_;
        Neo::Core::JobSystem* engineJobSystem_ = nullptr;
        std::unique_ptr<EngineJoltJobSystem> sharedJobSystem_;
        std::unique_ptr<JobSystemThreadPool> fallbackJobSystem_;
        JPH::JobSystem* physicsJobSystem_ = nullptr;
        bool initialized_ = false;
        bool factoryCreated_ = false;
        bool typesRegistered_ = false;
        struct PhysicsBodyRecord
        {
            entt::id_type entityId = 0;
            entt::entity entity = entt::null;
            BodyID bodyId{};
            bool keepUpright = false;
        };

        std::vector<PhysicsBodyRecord> sceneBodyRecords_{};
        std::unordered_map<entt::id_type, std::uint32_t> sceneBodyLookup_{};
        std::vector<PhysicsPose> currentSceneBodyPoses_{};
        std::vector<PhysicsPose> previousSceneBodyPoses_{};
        std::unordered_map<std::string, CollisionMeshCacheEntry> collisionMeshCache_{};
        float accumulator_ = 0.0f;
        int substepsThisFrame_ = 0;
        FrameStats frameStats_{};
    };
