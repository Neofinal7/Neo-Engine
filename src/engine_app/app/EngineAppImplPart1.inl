    public:
        ~EngineAppImpl()
        {
            Shutdown();
        }

        int Run(HINSTANCE instance, int showCommand)
        {
            try
            {
                Neo::Core::Platform::EnableHighDpiAwareness();

                if (!CreateAppWindow(instance))
                {
                    return -1;
                }

                Neo::Core::Platform::DebugPrint("Neo Engine startup\n");
                renderer_.Initialize(hwnd_, clientWidth_, clientHeight_);
                physics_.Initialize();
                InitializeLauncherState();

                ShowWindow(hwnd_, showCommand);
                UpdateWindow(hwnd_);

                MSG msg{};

                while (msg.message != WM_QUIT)
                {
                    while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE))
                    {
                        TranslateMessage(&msg);
                        DispatchMessage(&msg);
                    }

                    if (msg.message == WM_QUIT)
                    {
                        break;
                    }

                    if (!renderer_.CanRender())
                    {
                        WaitMessage();
                        continue;
                    }

                    frameArena_.BeginFrame();
                    const Neo::Core::FrameInfo frameInfo = framePipeline_.BeginFrame();
                    const float deltaSeconds = static_cast<float>(frameInfo.deltaSeconds);

                    framePipeline_.RunStage("Physics", [this, deltaSeconds]()
                        {
                            if (viewportMode_ == ViewportMode::Play && !simulationPaused_)
                            {
                                physics_.Step(deltaSeconds);
                            }
                        });

                    framePipeline_.RunStage("Editor", [this, deltaSeconds]()
                        {
                            renderer_.BeginFrame();
                            BuildUi(deltaSeconds);
                            renderer_.EndFrame();
                        });

                    framePipeline_.EndFrame();
                }

                const int exitCode = static_cast<int>(msg.wParam);
                Shutdown();
                return exitCode;
            }
            catch (const std::exception& ex)
            {
                Shutdown();
                MessageBoxA(nullptr, ex.what(), "Neo Engine Error", MB_OK | MB_ICONERROR);
                return -1;
            }
        }

    private:
        bool CreateAppWindow(HINSTANCE instance)
        {
            constexpr wchar_t kClassName[] = L"NeoEngineWindowClass";

            WNDCLASSEXW windowClass{};
            windowClass.cbSize = sizeof(windowClass);
            windowClass.style = CS_HREDRAW | CS_VREDRAW;
            windowClass.lpfnWndProc = &EngineAppImpl::WndProc;
            windowClass.hInstance = instance;
            windowClass.hCursor = LoadCursor(nullptr, IDC_ARROW);
            windowClass.lpszClassName = kClassName;

            if (!RegisterClassExW(&windowClass))
            {
                const DWORD lastError = GetLastError();
                if (lastError != ERROR_CLASS_ALREADY_EXISTS)
                {
                    return false;
                }
            }

            RECT rect{ 0, 0, static_cast<LONG>(clientWidth_), static_cast<LONG>(clientHeight_) };
            AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);

            hwnd_ = CreateWindowExW(
                0,
                kClassName,
                L"Neo Engine",
                WS_OVERLAPPEDWINDOW,
                CW_USEDEFAULT,
                CW_USEDEFAULT,
                rect.right - rect.left,
                rect.bottom - rect.top,
                nullptr,
                nullptr,
                instance,
                this);

            return hwnd_ != nullptr;
        }

        void Shutdown()
        {
            if (shutDown_)
            {
                return;
            }

            if (currentProject_.IsValid())
            {
                SaveAll();
            }

            engineJobSystem_.Shutdown();
            renderer_.Shutdown();
            physics_.Shutdown();
            shutDown_ = true;
        }

        void InitializeLauncherState()
        {
            mode_ = AppMode::Launcher;
            showDemoWindow_ = false;
            contentDrawerOpen_ = false;
            contentDrawerAnimation_ = 0.0f;
            contentCategory_ = ContentCategory::All;
            projectDirty_ = false;
            saveStatusTimer_ = 0.0f;
            saveStatusMessage_.clear();
            launcherSection_ = LauncherSection::Projects;
            currentProject_ = Neo::Core::Project{};

            const std::string currentLocation = std::filesystem::current_path().generic_string();
            recentProjectsFile_ = std::filesystem::current_path() / "NeoEngine.recent";
            std::snprintf(launcherProjectName_.data(), launcherProjectName_.size(), "%s", "NewProject");
            launcherProjectLocation_[0] = '\0';
            std::snprintf(openProjectPath_.data(), openProjectPath_.size(), "%s", currentLocation.c_str());

            LoadRecentProjects();
            UpdateWindowTitle();
        }

        void UpdateWindowTitle()
        {
            std::wstring title;
            if (mode_ == AppMode::Launcher)
            {
                title = L"Neo Engine Launcher";
            }
            else
            {
                title = L"Neo Engine";
                if (currentProject_.IsValid())
                {
                    const std::string projectName = currentProject_.Info().name + (projectDirty_ ? " *" : "");
                    title += L" - ";
                    title += std::wstring(projectName.begin(), projectName.end());
                }
            }

            SetWindowTextW(hwnd_, title.c_str());
        }

        void LoadRecentProjects()
        {
            recentProjects_.clear();
            std::ifstream file(recentProjectsFile_);
            if (!file)
            {
                return;
            }

            std::string line;
            while (std::getline(file, line))
            {
                if (!line.empty())
                {
                    recentProjects_.emplace_back(line);
                }
            }

            if (!recentProjects_.empty())
            {
                const std::string mostRecent = recentProjects_.front().generic_string();
                std::snprintf(openProjectPath_.data(), openProjectPath_.size(), "%s", mostRecent.c_str());
            }
        }

        void SaveRecentProjects() const
        {
            std::ofstream file(recentProjectsFile_, std::ios::trunc);
            if (!file)
            {
                return;
            }

            for (const std::filesystem::path& projectPath : recentProjects_)
            {
                file << projectPath.generic_string() << '\n';
            }
        }

        void AddRecentProject(const std::filesystem::path& projectPath)
        {
            recentProjects_.erase(std::remove(recentProjects_.begin(), recentProjects_.end(), projectPath), recentProjects_.end());
            recentProjects_.insert(recentProjects_.begin(), projectPath);
            if (recentProjects_.size() > 8)
            {
                recentProjects_.resize(8);
            }
            SaveRecentProjects();
        }

        bool CreateProjectFromLauncher()
        {
            std::string errorMessage;
            const std::string locationText = launcherProjectLocation_.data();
            if (locationText.empty())
            {
                MessageBoxA(hwnd_, "Choose a project folder before creating a project.", "Create Project Failed", MB_OK | MB_ICONWARNING);
                return false;
            }

            std::error_code ec;
            std::filesystem::path projectRoot = std::filesystem::absolute(std::filesystem::path(locationText), ec);
            if (ec)
            {
                ec.clear();
                projectRoot = std::filesystem::path(locationText);
            }

            const std::string projectName = launcherProjectName_.data();
            if (!currentProject_.Create(projectRoot, projectName, &errorMessage))
            {
                MessageBoxA(hwnd_, errorMessage.c_str(), "Create Project Failed", MB_OK | MB_ICONERROR);
                return false;
            }

            AddRecentProject(currentProject_.RootPath());
            BeginProjectLoading();
            const std::string createdProjectRoot = currentProject_.RootPath().generic_string();
            std::snprintf(openProjectPath_.data(), openProjectPath_.size(), "%s", createdProjectRoot.c_str());
            return true;
        }

        bool OpenProjectFromLauncher(const std::filesystem::path& projectPath)
        {
            std::string errorMessage;
            if (!currentProject_.Open(projectPath, &errorMessage))
            {
                MessageBoxA(hwnd_, errorMessage.c_str(), "Open Project Failed", MB_OK | MB_ICONERROR);
                return false;
            }

            AddRecentProject(currentProject_.RootPath());
            BeginProjectLoading();
            const std::string projectRoot = currentProject_.RootPath().generic_string();
            std::snprintf(openProjectPath_.data(), openProjectPath_.size(), "%s", projectRoot.c_str());
            return true;
        }

        void ResetSceneGraphToDefaults()
        {
            sceneNodes_ =
            {
                SceneNodeState{ SceneNodeKind::EditorCamera, "Editor Camera", TransformState{ { 0.0f, 2.5f, -8.0f }, { -2.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f } } },
                SceneNodeState{ SceneNodeKind::DynamicBox, "Cube", TransformState{ { 0.0f, 3.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f } } }
            };
            for (SceneNodeState& node : sceneNodes_)
            {
                if (IsMaterialMeshNodeKind(node.kind))
                {
                    node.material = DefaultMaterialState();
                }
            }
            sceneNodes_[1].mobility = NodeMobility::Movable;
            sceneNodes_[1].physics.simulate = true;
            selectedSceneNodes_.assign(sceneNodes_.size(), false);
            selectedSceneNode_ = -1;
            selectionPivotSceneNode_ = -1;
            playSessionTransformBackup_.clear();
        }

        void EnsureSelectionStorageMatchesSceneNodes()
        {
            SanitizeSceneSelection();
        }

        void ActivateProject()
        {
            mode_ = AppMode::Editor;
            showEditorOverlays_ = true;
            projectDirty_ = false;
            saveStatusTimer_ = 0.0f;
            saveStatusMessage_ = "Loaded project";
            contentDrawerOpen_ = false;
            contentSearch_[0] = '\0';
            contentFolder_.clear();
            selectedContentItem_ = 0;
            contentCategory_ = ContentCategory::All;
            staticMeshEditorOpen_ = false;
            staticMeshEditorAssetPath_.clear();
            staticMeshEditorUndoStack_.clear();
            staticMeshEditorEditTransactionActive_ = false;
            staticMeshEditorGizmoActive_ = false;
            meshCollisionSettings_.clear();
            SyncCameraNodeFromCameraState();
            physics_.ClearSceneBodies();
            QueueExistingProjectTexturesForCompression();
            QueueExistingProjectMeshesForConversion();

            UpdateWindowTitle();
        }

        void BeginProjectLoading()
        {
            projectLoadActive_ = true;
            projectLoadStage_ = 0;
            projectLoadStageTime_ = 0.0f;
            projectLoadElapsed_ = 0.0f;
            projectLoadProgress_ = 0.0f;
            projectLoadMessage_ = "Starting project load";
            projectLoadShaderCompileCount_ = 0;
            mode_ = AppMode::Loading;
            viewportMode_ = ViewportMode::Edit;
            gizmoMode_ = GizmoMode::Translate;
            simulationPaused_ = false;
            viewportCameraActive_ = false;
            camera_ = CameraState{};
            ResetSceneGraphToDefaults();
            UpdateWindowTitle();
        }

        void UpdateProjectLoading(float deltaSeconds)
        {
            if (!projectLoadActive_)
            {
                return;
            }

            constexpr std::array<float, 5> kStageDurations{ 0.18f, 0.22f, 0.20f, 0.22f, 0.18f };
            constexpr std::array<const char*, 5> kStageLabels
            {
                "Loading content database",
                "Refreshing asset index",
                "Loading editor state",
                "Compiling shaders",
                "Preparing viewport and UI"
            };

            projectLoadElapsed_ += deltaSeconds;
            projectLoadStageTime_ += deltaSeconds;

            while (projectLoadStage_ < kStageDurations.size() && projectLoadStageTime_ >= kStageDurations[projectLoadStage_])
            {
                projectLoadStageTime_ -= kStageDurations[projectLoadStage_];

                switch (projectLoadStage_)
                {
                case 0:
                    assetDatabase_.SetRoot(currentProject_.ContentPath());
                    EnsureDefaultShaderAsset();
                    projectLoadMessage_ = "Loading content database";
                    break;
                case 1:
                    assetDatabase_.Refresh();
                    projectLoadMessage_ = "Refreshing asset index";
                    break;
                case 2:
                    LoadEditorState();
                    projectLoadMessage_ = "Loading editor state";
                    break;
                case 3:
                    projectLoadShaderCompileCount_ = renderer_.PrecompileMaterialShaders(currentProject_.ContentPath(), sceneNodes_);
                    projectLoadMessage_ = projectLoadShaderCompileCount_ > 0 ? "Compiling shaders" : "Shader cache ready";
                    break;
                case 4:
                    dockLayoutInitialized_ = false;
                    projectLoadMessage_ = "Preparing viewport and UI";
                    break;
                default:
                    break;
                }

                ++projectLoadStage_;
                projectLoadProgress_ = std::min(1.0f, static_cast<float>(projectLoadStage_) / static_cast<float>(kStageDurations.size()));
            }

            if (projectLoadStage_ < kStageDurations.size())
            {
                const float stageProgress = std::clamp(projectLoadStageTime_ / kStageDurations[projectLoadStage_], 0.0f, 1.0f);
                projectLoadProgress_ = (static_cast<float>(projectLoadStage_) + stageProgress) / static_cast<float>(kStageDurations.size());
                projectLoadMessage_ = kStageLabels[projectLoadStage_];
            }
            else if (projectLoadElapsed_ >= 0.80f)
            {
                projectLoadProgress_ = 1.0f;
                projectLoadMessage_ = "Finalizing editor";
                projectLoadActive_ = false;
                ActivateProject();
            }
            else
            {
                projectLoadProgress_ = 1.0f;
                projectLoadMessage_ = "Finalizing editor";
            }
        }

        void ReturnToLauncher()
        {
            SaveAll();
            mode_ = AppMode::Launcher;
            launcherSection_ = LauncherSection::Projects;
            UpdateWindowTitle();
        }

        void SaveAll()
        {
            if (!currentProject_.IsValid())
            {
                return;
            }

            const bool editorSaved = SaveEditorState();
            std::string errorMessage;
            const bool manifestSaved = currentProject_.SaveManifest(&errorMessage);
            if (editorSaved && manifestSaved)
            {
                projectDirty_ = false;
                saveStatusMessage_ = "Saved";
                saveStatusTimer_ = 2.0f;
                UpdateWindowTitle();
            }
            else
            {
                projectDirty_ = true;
                saveStatusMessage_ = errorMessage.empty() ? "Save failed" : errorMessage;
                saveStatusTimer_ = 3.0f;
                Neo::Core::Platform::DebugPrint(saveStatusMessage_);
                Neo::Core::Platform::DebugPrint("\n");
                UpdateWindowTitle();
            }
        }

        bool SaveEditorState()
        {
            if (!currentProject_.IsValid())
            {
                return false;
            }

            std::error_code ec;
            std::filesystem::create_directories(currentProject_.SavedPath(), ec);

            std::ofstream file(currentProject_.EditorStatePath(), std::ios::trunc);
            if (!file)
            {
                return false;
            }

            file << "selected=" << PrimarySelectedSceneNodeIndex() << '\n';
            file << "selectedContent=" << selectedContentItem_ << '\n';
            file << "contentDrawer=" << (contentDrawerOpen_ ? 1 : 0) << '\n';
            file << "contentSearch=" << contentSearch_.data() << '\n';
            file << "contentFolder=" << contentFolder_ << '\n';
            file << "cameraPos=" << camera_.position[0] << ',' << camera_.position[1] << ',' << camera_.position[2] << '\n';
            file << "cameraYaw=" << camera_.yawDegrees << '\n';
            file << "cameraPitch=" << camera_.pitchDegrees << '\n';
            file << "contentCategory=" << static_cast<int>(contentCategory_) << '\n';
            file << "statsDisplayMode=" << static_cast<int>(statsDisplayMode_) << '\n';
            file << "viewportMode=" << static_cast<int>(viewportMode_) << '\n';
            file << "gizmoMode=" << static_cast<int>(gizmoMode_) << '\n';
            file << "sceneCount=" << sceneNodes_.size() << '\n';

            for (size_t i = 0; i < sceneNodes_.size(); ++i)
            {
                const SceneNodeState& node = sceneNodes_[i];
                file << "scene." << i << ".kind=" << static_cast<int>(node.kind) << '\n';
                file << "scene." << i << ".name=" << node.name << '\n';
                file << "scene." << i << ".pos=" << node.transform.position[0] << ',' << node.transform.position[1] << ',' << node.transform.position[2] << '\n';
                file << "scene." << i << ".rot=" << node.transform.rotation[0] << ',' << node.transform.rotation[1] << ',' << node.transform.rotation[2] << '\n';
                file << "scene." << i << ".scl=" << node.transform.scale[0] << ',' << node.transform.scale[1] << ',' << node.transform.scale[2] << '\n';
                file << "scene." << i << ".asset=" << node.assetPath << '\n';
                file << "scene." << i << ".shader=" << node.material.shaderPath << '\n';
                file << "scene." << i << ".texBaseColor=" << node.material.baseColorTexture << '\n';
                file << "scene." << i << ".texNormal=" << node.material.normalTexture << '\n';
                file << "scene." << i << ".texMetallic=" << node.material.metallicTexture << '\n';
                file << "scene." << i << ".texRoughness=" << node.material.roughnessTexture << '\n';
                file << "scene." << i << ".texSpecular=" << node.material.specularTexture << '\n';
                file << "scene." << i << ".mobility=" << static_cast<int>(node.mobility) << '\n';
                file << "scene." << i << ".physicsSimulate=" << (node.physics.simulate ? 1 : 0) << '\n';
                file << "scene." << i << ".physicsParams="
                    << node.physics.mass << ','
                    << node.physics.friction << ','
                    << node.physics.restitution << ','
                    << node.physics.linearDamping << ','
                    << node.physics.angularDamping << '\n';
                file << "scene." << i << ".lightColor=" << node.light.color[0] << ',' << node.light.color[1] << ',' << node.light.color[2] << '\n';
                file << "scene." << i << ".lightParams=" << node.light.intensity << ',' << node.light.range << '\n';
                file << "scene." << i << ".lightTuning=" << node.light.sourceRadius << ',' << node.light.falloff << ',' << node.light.diffuseStrength << ',' << node.light.specularStrength << '\n';
                file << "scene." << i << ".lightSun=" << node.light.sunIntensity << ',' << node.light.sunSize << '\n';
                file << "scene." << i << ".skyHorizon=" << node.sky.horizonColor[0] << ',' << node.sky.horizonColor[1] << ',' << node.sky.horizonColor[2] << '\n';
                file << "scene." << i << ".skyGround=" << node.sky.groundColor[0] << ',' << node.sky.groundColor[1] << ',' << node.sky.groundColor[2] << '\n';
                file << "scene." << i << ".skyParams=" << node.sky.density << ',' << node.sky.haze << '\n';
                file << "scene." << i << ".ppUnbound=" << (node.postProcess.unbound ? 1 : 0) << '\n';
                file << "scene." << i << ".ppExposure=" << node.postProcess.exposure << '\n';
                file << "scene." << i << ".ppTaaEnabled=" << (node.postProcess.taaEnabled ? 1 : 0) << '\n';
                file << "scene." << i << ".ppTaaLongestVelocity=" << (node.postProcess.taaAllowLongestVelocityVector ? 1 : 0) << '\n';
                file << "scene." << i << ".ppTaaDepthThreshold=" << (node.postProcess.taaAllowDepthThreshold ? 1 : 0) << '\n';
                file << "scene." << i << ".ppTaaVarianceClipping=" << (node.postProcess.taaAllowVarianceClipping ? 1 : 0) << '\n';
                file << "scene." << i << ".ppTaaYCoCg=" << (node.postProcess.taaAllowYCoCg ? 1 : 0) << '\n';
                file << "scene." << i << ".ppTaaBicubicFilter=" << (node.postProcess.taaAllowBicubicFilter ? 1 : 0) << '\n';
                file << "scene." << i << ".ppTaaNeighbourhoodSampling=" << (node.postProcess.taaAllowNeighbourhoodSampling ? 1 : 0) << '\n';
                file << "scene." << i << ".ppTaaPreferBlueNoise=" << (node.postProcess.taaPreferBlueNoise ? 1 : 0) << '\n';
                file << "scene." << i << ".ppTaaSharpness=" << node.postProcess.taaSharpness << '\n';
                file << "scene." << i << ".ppTaaMinVarianceGamma=" << node.postProcess.taaMinVarianceGamma << '\n';
                file << "scene." << i << ".ppTaaMaxVarianceGamma=" << node.postProcess.taaMaxVarianceGamma << '\n';
                file << "scene." << i << ".ppTaaVarianceIntersectionMaxT=" << node.postProcess.taaVarianceIntersectionMaxT << '\n';
                file << "scene." << i << ".ppTaaDepthDifference=" << node.postProcess.taaDepthDifference << '\n';
                file << "scene." << i << ".ppTaaVelocityRejectionPixels=" << node.postProcess.taaVelocityRejectionPixels << '\n';
                file << "scene." << i << ".ppTaaPreviousDepthBias=" << node.postProcess.taaPreviousDepthBias << '\n';
                file << "scene." << i << ".ppTaaBicubicFilterSharpness=" << node.postProcess.taaBicubicFilterSharpness << '\n';
            }

            return static_cast<bool>(file);
        }

        void LoadEditorState()
        {
            if (!currentProject_.IsValid())
            {
                return;
            }

            std::ifstream file(currentProject_.EditorStatePath());
            if (!file)
            {
                return;
            }

            try
            {
                std::string line;
                while (std::getline(file, line))
                {
                    const std::size_t equals = line.find('=');
                    if (equals == std::string::npos)
                    {
                        continue;
                    }

                    const std::string key = line.substr(0, equals);
                    const std::string value = line.substr(equals + 1);
                    if (key == "selected")
                    {
                        const int savedSelection = std::stoi(value);
                        if (IsValidSceneNodeIndex(savedSelection))
                        {
                            SetSingleSceneSelection(savedSelection, false);
                        }
                        else
                        {
                            ClearSceneSelection(false);
                        }
                    }
                    else if (key == "selectedContent")
                    {
                        selectedContentItem_ = std::max(0, std::stoi(value));
                    }
                    else if (key == "contentDrawer")
                    {
                        contentDrawerOpen_ = std::stoi(value) != 0;
                    }
                    else if (key == "contentSearch")
                    {
                        std::snprintf(contentSearch_.data(), contentSearch_.size(), "%s", value.c_str());
                    }
                    else if (key == "contentFolder")
                    {
                        std::filesystem::path savedContentFolder = std::filesystem::path(value).lexically_normal();
                        if (savedContentFolder.is_absolute())
                        {
                            savedContentFolder.clear();
                        }
                        contentFolder_ = savedContentFolder.generic_string();
                        if (contentFolder_ == "." || contentFolder_.rfind("../", 0) == 0 || contentFolder_ == "..")
                        {
                            contentFolder_.clear();
                        }
                    }
                    else if (key == "cameraPos")
                    {
                        std::sscanf(value.c_str(), "%f,%f,%f", &camera_.position[0], &camera_.position[1], &camera_.position[2]);
                    }
                    else if (key == "cameraYaw")
                    {
                        camera_.yawDegrees = std::stof(value);
                    }
                    else if (key == "cameraPitch")
                    {
                        camera_.pitchDegrees = std::stof(value);
                    }
                    else if (key == "contentCategory")
                    {
                        contentCategory_ = static_cast<ContentCategory>(std::clamp(std::stoi(value), 0, 6));
                    }
                    else if (key == "statsDisplayMode")
                    {
                        statsDisplayMode_ = static_cast<StatsDisplayMode>(std::clamp(std::stoi(value), 0, 2));
                    }
                    else if (key == "viewportMode")
                    {
                        viewportMode_ = static_cast<ViewportMode>(std::clamp(std::stoi(value), 0, 1));
                    }
                    else if (key == "gizmoMode")
                    {
                        gizmoMode_ = static_cast<GizmoMode>(std::clamp(std::stoi(value), 0, 2));
                    }
                    else if (key == "sceneCount")
                    {
                        const int sceneCount = std::max(1, std::stoi(value));
                        sceneNodes_.resize(static_cast<std::size_t>(sceneCount));
                        selectedSceneNodes_.assign(sceneNodes_.size(), false);
                    }
                    else if (key.rfind("scene.", 0) == 0)
                    {
                        const std::size_t dot = key.find('.', 6);
                        if (dot == std::string::npos)
                        {
                            continue;
                        }

                        const int index = std::stoi(key.substr(6, dot - 6));
                        if (index < 0 || static_cast<size_t>(index) >= sceneNodes_.size())
                        {
                            continue;
                        }

                        SceneNodeState& node = sceneNodes_[static_cast<size_t>(index)];
                        const std::string field = key.substr(dot + 1);
                        if (field == "kind")
                        {
                            if (index != kEditorCameraNodeIndex)
                            {
                                node.kind = static_cast<SceneNodeKind>(std::clamp(std::stoi(value), 0, 10));
                            }
                        }
                        else if (field == "name")
                        {
                            if (index != kEditorCameraNodeIndex)
                            {
                                node.name = value;
                            }
                        }
                        else if (field == "pos")
                        {
                            std::sscanf(value.c_str(), "%f,%f,%f", &node.transform.position[0], &node.transform.position[1], &node.transform.position[2]);
                        }
                        else if (field == "rot")
                        {
                            std::sscanf(value.c_str(), "%f,%f,%f", &node.transform.rotation[0], &node.transform.rotation[1], &node.transform.rotation[2]);
                        }
                        else if (field == "scl")
                        {
                            std::sscanf(value.c_str(), "%f,%f,%f", &node.transform.scale[0], &node.transform.scale[1], &node.transform.scale[2]);
                        }
                        else if (field == "asset")
                        {
                            node.assetPath = value;
                        }
                        else if (field == "shader")
                        {
                            node.material.shaderPath = value;
                        }
                        else if (field == "texBaseColor")
                        {
                            node.material.baseColorTexture = value;
                        }
                        else if (field == "texNormal")
                        {
                            node.material.normalTexture = value;
                        }
                        else if (field == "texMetallic")
                        {
                            node.material.metallicTexture = value;
                        }
                        else if (field == "texRoughness")
                        {
                            node.material.roughnessTexture = value;
                        }
                        else if (field == "texSpecular")
                        {
                            node.material.specularTexture = value;
                        }
                        else if (field == "mobility")
                        {
                            node.mobility = static_cast<NodeMobility>(std::clamp(std::stoi(value), 0, 1));
                        }
                        else if (field == "physicsSimulate")
                        {
                            node.physics.simulate = std::stoi(value) != 0;
                        }
                        else if (field == "physicsParams")
                        {
                            std::sscanf(value.c_str(), "%f,%f,%f,%f,%f",
                                &node.physics.mass,
                                &node.physics.friction,
                                &node.physics.restitution,
                                &node.physics.linearDamping,
                                &node.physics.angularDamping);
                        }
                        else if (field == "lightColor")
                        {
                            std::sscanf(value.c_str(), "%f,%f,%f",
                                &node.light.color[0],
                                &node.light.color[1],
                                &node.light.color[2]);
                        }
                        else if (field == "lightParams")
                        {
                            std::sscanf(value.c_str(), "%f,%f",
                                &node.light.intensity,
                                &node.light.range);
                        }
                        else if (field == "lightTuning")
                        {
                            std::sscanf(value.c_str(), "%f,%f,%f,%f",
                                &node.light.sourceRadius,
                                &node.light.falloff,
                                &node.light.diffuseStrength,
                                &node.light.specularStrength);
                        }
                        else if (field == "lightSun")
                        {
                            std::sscanf(value.c_str(), "%f,%f",
                                &node.light.sunIntensity,
                                &node.light.sunSize);
                        }
                        else if (field == "skyHorizon")
                        {
                            std::sscanf(value.c_str(), "%f,%f,%f",
                                &node.sky.horizonColor[0],
                                &node.sky.horizonColor[1],
                                &node.sky.horizonColor[2]);
                        }
                        else if (field == "skyGround")
                        {
                            std::sscanf(value.c_str(), "%f,%f,%f",
                                &node.sky.groundColor[0],
                                &node.sky.groundColor[1],
                                &node.sky.groundColor[2]);
                        }
                        else if (field == "skyParams")
                        {
                            std::sscanf(value.c_str(), "%f,%f",
                                &node.sky.density,
                                &node.sky.haze);
                        }
                        else if (field == "ppUnbound")
                        {
                            node.postProcess.unbound = std::stoi(value) != 0;
                        }
                        else if (field == "ppExposure")
                        {
                            node.postProcess.exposure = std::stof(value);
                        }
                        else if (field == "ppTaaEnabled")
                        {
                            node.postProcess.taaEnabled = std::stoi(value) != 0;
                        }
                        else if (field == "ppTaaLongestVelocity")
                        {
                            node.postProcess.taaAllowLongestVelocityVector = std::stoi(value) != 0;
                        }
                        else if (field == "ppTaaDepthThreshold")
                        {
                            node.postProcess.taaAllowDepthThreshold = std::stoi(value) != 0;
                        }
                        else if (field == "ppTaaVarianceClipping")
                        {
                            node.postProcess.taaAllowVarianceClipping = std::stoi(value) != 0;
                        }
                        else if (field == "ppTaaYCoCg")
                        {
                            node.postProcess.taaAllowYCoCg = std::stoi(value) != 0;
                        }
                        else if (field == "ppTaaBicubicFilter")
                        {
                            node.postProcess.taaAllowBicubicFilter = std::stoi(value) != 0;
                        }
                        else if (field == "ppTaaNeighbourhoodSampling")
                        {
                            node.postProcess.taaAllowNeighbourhoodSampling = std::stoi(value) != 0;
                        }
                        else if (field == "ppTaaPreferBlueNoise")
                        {
                            node.postProcess.taaPreferBlueNoise = std::stoi(value) != 0;
                        }
                        else if (field == "ppTaaSharpness")
                        {
                            node.postProcess.taaSharpness = std::stof(value);
                        }
                        else if (field == "ppTaaMinVarianceGamma")
                        {
                            node.postProcess.taaMinVarianceGamma = std::stof(value);
                        }
                        else if (field == "ppTaaMaxVarianceGamma")
                        {
                            node.postProcess.taaMaxVarianceGamma = std::stof(value);
                        }
                        else if (field == "ppTaaVarianceIntersectionMaxT")
                        {
                            node.postProcess.taaVarianceIntersectionMaxT = std::stof(value);
                        }
                        else if (field == "ppTaaDepthDifference")
                        {
                            node.postProcess.taaDepthDifference = std::stof(value);
                        }
                        else if (field == "ppTaaVelocityRejectionPixels")
                        {
                            node.postProcess.taaVelocityRejectionPixels = std::stof(value);
                        }
                        else if (field == "ppTaaPreviousDepthBias")
                        {
                            node.postProcess.taaPreviousDepthBias = std::stof(value);
                        }
                        else if (field == "ppTaaBicubicFilterSharpness")
                        {
                            node.postProcess.taaBicubicFilterSharpness = std::stof(value);
                        }
                    }
                }
            }
            catch (...)
            {
            }

            EnsureSelectionStorageMatchesSceneNodes();
            if (sceneNodes_.empty())
            {
                sceneNodes_.push_back(SceneNodeState{});
            }
            sceneNodes_[0].kind = SceneNodeKind::EditorCamera;
            sceneNodes_[0].name = "Editor Camera";
            renderer_.ResetTemporalHistory();
        }

        static constexpr int kEditorCameraNodeIndex = 0;
        static constexpr int kBuiltinSceneNodeCount = 1;

        bool IsValidSceneNodeIndex(int index) const
        {
            return index >= 0 && static_cast<std::size_t>(index) < sceneNodes_.size();
        }

        bool IsUserFacingSceneNodeIndex(int index) const
        {
            return IsValidSceneNodeIndex(index)
                && sceneNodes_[static_cast<std::size_t>(index)].kind != SceneNodeKind::EditorCamera;
        }

        void SanitizeSceneSelection()
        {
            if (selectedSceneNodes_.size() != sceneNodes_.size())
            {
                selectedSceneNodes_.assign(sceneNodes_.size(), false);
                selectedSceneNode_ = -1;
                selectionPivotSceneNode_ = -1;
                return;
            }

            for (std::size_t i = 0; i < selectedSceneNodes_.size(); ++i)
            {
                if (!IsUserFacingSceneNodeIndex(static_cast<int>(i)))
                {
                    selectedSceneNodes_[i] = false;
                }
            }

            if (!IsUserFacingSceneNodeIndex(selectedSceneNode_)
                || !selectedSceneNodes_[static_cast<std::size_t>(selectedSceneNode_)])
            {
                selectedSceneNode_ = -1;
            }

            if (!IsUserFacingSceneNodeIndex(selectionPivotSceneNode_)
                || !selectedSceneNodes_[static_cast<std::size_t>(selectionPivotSceneNode_)])
            {
                selectionPivotSceneNode_ = -1;
            }

            if (selectedSceneNode_ < 0)
            {
                for (std::size_t i = 0; i < selectedSceneNodes_.size(); ++i)
                {
                    if (selectedSceneNodes_[i] && IsUserFacingSceneNodeIndex(static_cast<int>(i)))
                    {
                        selectedSceneNode_ = static_cast<int>(i);
                        break;
                    }
                }
            }

            if (selectionPivotSceneNode_ < 0)
            {
                selectionPivotSceneNode_ = selectedSceneNode_;
            }
        }

        int PrimarySelectedSceneNodeIndex() const
        {
            if (IsUserFacingSceneNodeIndex(selectedSceneNode_) && selectedSceneNodes_[static_cast<std::size_t>(selectedSceneNode_)])
            {
                return selectedSceneNode_;
            }

            for (std::size_t i = 0; i < selectedSceneNodes_.size(); ++i)
            {
                if (selectedSceneNodes_[i] && IsUserFacingSceneNodeIndex(static_cast<int>(i)))
                {
                    return static_cast<int>(i);
                }
            }

            return -1;
        }

        bool HasSceneSelection() const
        {
            return PrimarySelectedSceneNodeIndex() >= 0;
        }

        bool IsSceneNodeSelected(int index) const
        {
            return IsUserFacingSceneNodeIndex(index) && selectedSceneNodes_[static_cast<std::size_t>(index)];
        }

        SceneNodeState* PrimarySelectedSceneNode()
        {
            const int index = PrimarySelectedSceneNodeIndex();
            if (!IsValidSceneNodeIndex(index))
            {
                return nullptr;
            }

            selectedSceneNode_ = index;
            return &sceneNodes_[static_cast<std::size_t>(index)];
        }

        const SceneNodeState* PrimarySelectedSceneNode() const
        {
            const int index = PrimarySelectedSceneNodeIndex();
            if (!IsValidSceneNodeIndex(index))
            {
                return nullptr;
            }

            return &sceneNodes_[static_cast<std::size_t>(index)];
        }

        void ClearSceneSelection(bool markDirty = false)
        {
            std::fill(selectedSceneNodes_.begin(), selectedSceneNodes_.end(), false);
            selectedSceneNode_ = -1;
            selectionPivotSceneNode_ = -1;
            if (markDirty)
            {
                MarkProjectDirty();
            }
        }

        void AddSceneSelection(int index, bool makePrimary = true, bool markDirty = true)
        {
            if (!IsUserFacingSceneNodeIndex(index))
            {
                return;
            }

            selectedSceneNodes_[static_cast<std::size_t>(index)] = true;
            if (makePrimary || selectedSceneNode_ < 0)
            {
                selectedSceneNode_ = index;
            }
            selectionPivotSceneNode_ = index;
            if (markDirty)
            {
                MarkProjectDirty();
            }
        }

        void SetSingleSceneSelection(int index, bool markDirty = true)
        {
            if (!IsUserFacingSceneNodeIndex(index))
            {
                ClearSceneSelection(markDirty);
                return;
            }

            std::fill(selectedSceneNodes_.begin(), selectedSceneNodes_.end(), false);
            selectedSceneNodes_[static_cast<std::size_t>(index)] = true;
            selectedSceneNode_ = index;
            selectionPivotSceneNode_ = index;
            if (markDirty)
            {
                MarkProjectDirty();
            }
        }

        void ToggleSceneSelection(int index)
        {
            if (!IsUserFacingSceneNodeIndex(index))
            {
                return;
            }

            const std::size_t storageIndex = static_cast<std::size_t>(index);
            selectedSceneNodes_[storageIndex] = !selectedSceneNodes_[storageIndex];
            if (selectedSceneNodes_[storageIndex])
            {
                selectedSceneNode_ = index;
                selectionPivotSceneNode_ = index;
            }
            else if (selectedSceneNode_ == index)
            {
                selectedSceneNode_ = PrimarySelectedSceneNodeIndex();
            }

            MarkProjectDirty();
        }

        void SelectSceneRange(int index)
        {
            if (!IsUserFacingSceneNodeIndex(index))
            {
                return;
            }

            const int rangeStart = IsUserFacingSceneNodeIndex(selectionPivotSceneNode_) ? selectionPivotSceneNode_ : index;
            const int first = std::min(rangeStart, index);
            const int last = std::max(rangeStart, index);
            for (int i = first; i <= last; ++i)
            {
                if (IsUserFacingSceneNodeIndex(i))
                {
                    selectedSceneNodes_[static_cast<std::size_t>(i)] = true;
                }
            }
            selectedSceneNode_ = index;
            MarkProjectDirty();
        }

        void ApplySceneSelectionClick(int index, bool ctrlDown, bool shiftDown)
        {
            if (!IsUserFacingSceneNodeIndex(index))
            {
                if (!ctrlDown && !shiftDown)
                {
                    ClearSceneSelection(true);
                }
                return;
            }

            if (shiftDown)
            {
                AddSceneSelection(index, true, true);
                return;
            }

            if (ctrlDown)
            {
                ToggleSceneSelection(index);
                return;
            }

            SetSingleSceneSelection(index);
        }

        bool IsBuiltinSceneNodeIndex(int index) const
        {
            return index >= 0 && index < kBuiltinSceneNodeCount;
        }

        bool IsSceneNodeRemovable(int index) const
        {
            return IsValidSceneNodeIndex(index) && !IsBuiltinSceneNodeIndex(index);
        }

        std::string NextSceneNodeName(SceneNodeKind kind) const
        {
            const char* baseName = "Object";
            switch (kind)
            {
            case SceneNodeKind::SceneCamera:
                baseName = "Camera";
                break;
            case SceneNodeKind::DynamicBox:
            case SceneNodeKind::StaticBox:
                baseName = "Cube";
                break;
            case SceneNodeKind::StaticMesh:
                baseName = "Static Mesh";
                break;
            case SceneNodeKind::DirectionalLight:
                baseName = "Directional Light";
                break;
            case SceneNodeKind::PointLight:
                baseName = "Point Light";
                break;
            case SceneNodeKind::SkyAtmosphere:
                baseName = "Sky Atmosphere";
                break;
            case SceneNodeKind::SkyLight:
                baseName = "Sky Light";
                break;
            case SceneNodeKind::PostProcessVolume:
                baseName = "Post Process Volume";
                break;
            default:
                break;
            }

            int suffix = 1;
            for (const SceneNodeState& node : sceneNodes_)
            {
                if (node.kind == kind
                    || ((kind == SceneNodeKind::StaticBox || kind == SceneNodeKind::DynamicBox)
                        && (node.kind == SceneNodeKind::StaticBox || node.kind == SceneNodeKind::DynamicBox)))
                {
                    ++suffix;
                }
            }

            return std::string(baseName) + " " + std::to_string(suffix);
        }

        TransformState DefaultAddedNodeTransform(SceneNodeKind kind) const
        {
            const Vec3f cameraPosition{ camera_.position[0], camera_.position[1], camera_.position[2] };
            const Vec3f cameraForward = GetCameraForward(camera_.yawDegrees, camera_.pitchDegrees);
            const Vec3f spawnPosition = cameraPosition + cameraForward * 6.0f;

            TransformState transform{};
            transform.position = { spawnPosition.x, spawnPosition.y, spawnPosition.z };
            transform.rotation = { 0.0f, 0.0f, 0.0f };
            transform.scale = { 1.0f, 1.0f, 1.0f };

            if (kind == SceneNodeKind::SceneCamera)
            {
                transform.rotation = { camera_.pitchDegrees, camera_.yawDegrees, 0.0f };
            }
            else if (kind == SceneNodeKind::StaticBox)
            {
                transform.position[1] = std::max(0.5f, transform.position[1]);
            }
            else if (kind == SceneNodeKind::DirectionalLight)
            {
                transform.position = { 0.0f, 6.0f, 0.0f };
                transform.rotation = { -45.0f, 35.0f, 0.0f };
            }
            else if (kind == SceneNodeKind::PointLight)
            {
                transform.position[1] = std::max(1.5f, transform.position[1]);
            }
            else if (kind == SceneNodeKind::SkyAtmosphere || kind == SceneNodeKind::SkyLight)
            {
                transform.position = { 0.0f, 3.0f, 0.0f };
                transform.scale = { 1.0f, 1.0f, 1.0f };
            }
            else if (kind == SceneNodeKind::PostProcessVolume)
            {
                transform.position = { camera_.position[0] + cameraForward.x * 6.0f, camera_.position[1] + cameraForward.y * 6.0f, camera_.position[2] + cameraForward.z * 6.0f };
                transform.scale = { 32.0f, 16.0f, 32.0f };
            }

            return transform;
        }

        TransformState DefaultInspectorResetTransform(const SceneNodeState& node)
        {
            TransformState transform{};
            switch (node.kind)
            {
            case SceneNodeKind::EditorCamera:
            case SceneNodeKind::SceneCamera:
            {
                CameraState camera{};
                transform.position = camera.position;
                transform.rotation = { camera.pitchDegrees, camera.yawDegrees, 0.0f };
                transform.scale = { 1.0f, 1.0f, 1.0f };
                break;
            }
            case SceneNodeKind::DynamicBox:
                transform.position = { 0.0f, 3.0f, 0.0f };
                break;
            case SceneNodeKind::StaticBox:
                transform.position = { 0.0f, 0.5f, 0.0f };
                break;
            case SceneNodeKind::DirectionalLight:
                transform.position = { 0.0f, 6.0f, 0.0f };
                transform.rotation = { -45.0f, 35.0f, 0.0f };
                break;
            case SceneNodeKind::PointLight:
                transform.position = { 0.0f, 3.0f, 0.0f };
                break;
            case SceneNodeKind::SkyAtmosphere:
            case SceneNodeKind::SkyLight:
                transform.position = { 0.0f, 3.0f, 0.0f };
                break;
            case SceneNodeKind::PostProcessVolume:
                transform.position = { 0.0f, 0.0f, 0.0f };
                transform.scale = { 32.0f, 16.0f, 32.0f };
                break;
            case SceneNodeKind::StaticMesh:
                if (!node.assetPath.empty())
                {
                    transform.scale = MeshCollisionSettingsForAsset(node.assetPath).defaultScale;
                }
                break;
            default:
                break;
            }
            return transform;
        }

        static bool InspectorFloatIsDefault(float value, float defaultValue, float tolerance = 0.0001f)
        {
            return std::fabs(value - defaultValue) <= tolerance;
        }

        template <std::size_t Count>
        static bool InspectorFloatArrayIsDefault(const std::array<float, Count>& value, const std::array<float, Count>& defaultValue, float tolerance = 0.0001f)
        {
            for (std::size_t index = 0; index < Count; ++index)
            {
                if (!InspectorFloatIsDefault(value[index], defaultValue[index], tolerance))
                {
                    return false;
                }
            }
            return true;
        }

        bool DrawInspectorDefaultReset(const char* id, bool isDefault, const char* tooltip = "Changed from default. Click to reset this value.")
        {
            if (isDefault)
            {
                return false;
            }

            ImGui::SameLine();
            ImGui::PushID(id);
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.42f, 0.78f, 1.0f, 1.0f));
            const bool clicked = ImGui::SmallButton("\xE2\x86\xB6");
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
            {
                ImGui::BeginTooltip();
                ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
                ImGui::TextUnformatted(tooltip);
                ImGui::PopTextWrapPos();
                ImGui::EndTooltip();
            }
            ImGui::PopID();
            return clicked;
        }

        bool MaterialStateIsDefault(const MaterialState& material) const
        {
            const MaterialState defaults = DefaultMaterialState();
            return material.shaderPath == defaults.shaderPath
                && material.baseColorTexture == defaults.baseColorTexture
                && material.normalTexture == defaults.normalTexture
                && material.metallicTexture == defaults.metallicTexture
                && material.roughnessTexture == defaults.roughnessTexture
                && material.specularTexture == defaults.specularTexture;
        }

        bool PhysicsStateIsDefault(const PhysicsState& physics, SceneNodeKind kind) const
        {
            const PhysicsState defaults = DefaultPhysicsState(kind);
            return physics.simulate == defaults.simulate
                && InspectorFloatIsDefault(physics.mass, defaults.mass)
                && InspectorFloatIsDefault(physics.friction, defaults.friction)
                && InspectorFloatIsDefault(physics.restitution, defaults.restitution)
                && InspectorFloatIsDefault(physics.linearDamping, defaults.linearDamping)
                && InspectorFloatIsDefault(physics.angularDamping, defaults.angularDamping);
        }

        std::filesystem::path DefaultShaderAbsolutePath() const
        {
            return currentProject_.ContentPath() / "Shaders" / "DefaultPbr.hlsl";
        }

        std::string DefaultShaderRelativePath() const
        {
            return "Shaders/DefaultPbr.hlsl";
        }

        MaterialState DefaultMaterialState() const
        {
            MaterialState material{};
            material.shaderPath = DefaultShaderRelativePath();
            return material;
        }

        NodeMobility DefaultMobility(SceneNodeKind kind) const
        {
            return kind == SceneNodeKind::DynamicBox ? NodeMobility::Movable : NodeMobility::Static;
        }

        PhysicsState DefaultPhysicsState(SceneNodeKind kind) const
        {
            PhysicsState physics{};
            physics.simulate = kind == SceneNodeKind::DynamicBox;
            return physics;
        }

        PostProcessVolumeState DefaultPostProcessVolumeState() const
        {
            PostProcessVolumeState state{};
            state.unbound = true;
            state.exposure = 1.0f;
            state.taaEnabled = true;
            state.taaAllowLongestVelocityVector = true;
            state.taaAllowDepthThreshold = true;
            state.taaAllowVarianceClipping = true;
            state.taaAllowYCoCg = true;
            state.taaAllowBicubicFilter = true;
            state.taaAllowNeighbourhoodSampling = true;
            state.taaPreferBlueNoise = false;
            state.taaSharpness = 0.5f;
            state.taaMinVarianceGamma = 0.75f;
            state.taaMaxVarianceGamma = 2.0f;
            state.taaVarianceIntersectionMaxT = 100.0f;
            state.taaDepthDifference = 0.002f;
            state.taaVelocityRejectionPixels = 128.0f;
            state.taaPreviousDepthBias = 0.001f;
            state.taaBicubicFilterSharpness = 0.5f;
            return state;
        }

        LightState DefaultLightState(SceneNodeKind kind) const
        {
            LightState light{};
            if (kind == SceneNodeKind::DirectionalLight)
            {
                light.intensity = 3.2f;
                light.range = 0.0f;
                light.sourceRadius = 0.55f;
                light.sunIntensity = 1.2f;
                light.sunSize = 0.006f;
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
                light.color = { 0.18f, 0.39f, 0.92f };
                light.intensity = 1.0f;
                light.range = 0.0f;
            }
            else if (kind == SceneNodeKind::SkyLight)
            {
                light.color = { 0.72f, 0.82f, 1.0f };
                light.intensity = 0.25f;
                light.range = 0.0f;
                light.diffuseStrength = 1.0f;
            }
            return light;
        }

        void PushUndoSnapshot()
        {
            if (viewportMode_ == ViewportMode::Play)
            {
                return;
            }

            undoStack_.push_back(EditorUndoState{
                ++editorUndoSequence_,
                sceneNodes_,
                selectedSceneNodes_,
                selectedSceneNode_,
                selectionPivotSceneNode_,
                camera_,
                playSessionTransformBackup_ });
            if (undoStack_.size() > 64)
            {
                undoStack_.erase(undoStack_.begin());
            }
        }

        void BeginSceneEditTransaction()
        {
            if (sceneEditTransactionActive_)
            {
                return;
            }

            PushUndoSnapshot();
            sceneEditTransactionActive_ = true;
        }

        void PushStaticMeshEditorUndoSnapshot(const std::string& relativePath, const MeshCollisionSettings& settings)
        {
            if (relativePath.empty())
            {
                return;
            }

            staticMeshEditorUndoStack_.push_back(StaticMeshEditorUndoState{ ++editorUndoSequence_, relativePath, settings });
            if (staticMeshEditorUndoStack_.size() > 64)
            {
                staticMeshEditorUndoStack_.erase(staticMeshEditorUndoStack_.begin());
            }
        }

        void BeginStaticMeshEditorEditTransaction(const std::string& relativePath, const MeshCollisionSettings& settingsBeforeEdit)
        {
            if (staticMeshEditorEditTransactionActive_)
            {
                return;
            }

            PushStaticMeshEditorUndoSnapshot(relativePath, settingsBeforeEdit);
            staticMeshEditorEditTransactionActive_ = true;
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

        void EndStaticMeshEditorEditTransactionIfIdle()
        {
            if (!staticMeshEditorEditTransactionActive_)
            {
                return;
            }

            if (!ImGui::IsAnyItemActive() && (!showEditorOverlays_ || !ImGuizmo::IsUsing()))
            {
                staticMeshEditorEditTransactionActive_ = false;
            }
        }

        bool UndoLastEditorChange()
        {
            if (undoStack_.empty() || viewportMode_ == ViewportMode::Play)
            {
                return false;
            }

            const EditorUndoState snapshot = undoStack_.back();
            undoStack_.pop_back();
            sceneNodes_ = snapshot.sceneNodes;
            selectedSceneNodes_ = snapshot.selectedSceneNodes;
            selectedSceneNode_ = snapshot.selectedSceneNode;
            selectionPivotSceneNode_ = snapshot.selectionPivotSceneNode;
            camera_ = snapshot.camera;
            playSessionTransformBackup_ = snapshot.playSessionTransformBackup;
            EnsureSelectionStorageMatchesSceneNodes();
            physics_.ClearSceneBodies();
            SyncCameraNodeFromCameraState();
            sceneEditTransactionActive_ = false;
            MarkProjectDirty();
            return true;
        }

        bool UndoLastStaticMeshEditorChange()
        {
            if (staticMeshEditorUndoStack_.empty())
            {
                return false;
            }

            const StaticMeshEditorUndoState snapshot = staticMeshEditorUndoStack_.back();
            staticMeshEditorUndoStack_.pop_back();
            if (snapshot.assetPath.empty())
            {
                return false;
            }

            meshCollisionSettings_[MeshAssetSettingsKey(snapshot.assetPath)] = snapshot.settings;
            SaveMeshCollisionSettings(snapshot.assetPath, snapshot.settings);
            RebuildPhysicsBodiesIfPlaying();
            staticMeshEditorEditTransactionActive_ = false;
            MarkProjectDirty();
            return true;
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

        void AddSceneNode(SceneNodeKind kind)
        {
            if (viewportMode_ == ViewportMode::Play)
            {
                return;
            }

            PushUndoSnapshot();
            SceneNodeState node{};
            node.kind = kind;
            node.name = NextSceneNodeName(kind);
            node.transform = DefaultAddedNodeTransform(kind);
            node.material = DefaultMaterialState();
            node.light = DefaultLightState(kind);
            node.mobility = DefaultMobility(kind);
            node.physics = DefaultPhysicsState(kind);
            sceneNodes_.push_back(std::move(node));
            selectedSceneNodes_.push_back(false);
            SetSingleSceneSelection(static_cast<int>(sceneNodes_.size()) - 1, false);
            MarkProjectDirty();
        }

        void AddStaticMeshNode(const std::string& assetPath)
        {
            if (viewportMode_ == ViewportMode::Play || assetPath.empty())
            {
                return;
            }

            PushUndoSnapshot();
            SceneNodeState node{};
            node.kind = SceneNodeKind::StaticMesh;
            node.name = NextSceneNodeName(SceneNodeKind::StaticMesh);
            node.transform = DefaultAddedNodeTransform(SceneNodeKind::StaticMesh);
            node.assetPath = assetPath;
            node.material = DefaultMaterialState();
            const MeshCollisionSettings& meshSettings = MeshCollisionSettingsForAsset(assetPath);
            node.transform.scale = meshSettings.defaultScale;
            if (!meshSettings.defaultShaderPath.empty())
            {
                node.material.shaderPath = meshSettings.defaultShaderPath;
            }
            node.mobility = DefaultMobility(SceneNodeKind::StaticMesh);
            node.physics = DefaultPhysicsState(SceneNodeKind::StaticMesh);
            sceneNodes_.push_back(std::move(node));
            selectedSceneNodes_.push_back(false);
            SetSingleSceneSelection(static_cast<int>(sceneNodes_.size()) - 1, false);
            MarkProjectDirty();
        }

        void DeleteSelectedSceneNodes()
        {
            if (viewportMode_ == ViewportMode::Play)
            {
                return;
            }

            std::vector<int> removableIndices;
            for (int index = 0; index < static_cast<int>(sceneNodes_.size()); ++index)
            {
                if (IsSceneNodeSelected(index) && IsSceneNodeRemovable(index))
                {
                    removableIndices.push_back(index);
                }
            }

            if (removableIndices.empty())
            {
                return;
            }

            PushUndoSnapshot();
            std::sort(removableIndices.begin(), removableIndices.end(), std::greater<int>());
            for (int index : removableIndices)
            {
                sceneNodes_.erase(sceneNodes_.begin() + index);
                selectedSceneNodes_.erase(selectedSceneNodes_.begin() + index);
            }
            ClearSceneSelection(false);
            MarkProjectDirty();
        }

        void SyncCameraNodeFromCameraState()
        {
            SceneNodeState& node = sceneNodes_[kEditorCameraNodeIndex];
            node.transform.position = camera_.position;
            node.transform.rotation = { camera_.pitchDegrees, camera_.yawDegrees, 0.0f };
            node.transform.scale = { 1.0f, 1.0f, 1.0f };
        }

        void ApplyCameraNodeToCameraState()
        {
            const SceneNodeState& node = sceneNodes_[kEditorCameraNodeIndex];
            camera_.position = node.transform.position;
            camera_.yawDegrees = node.transform.rotation[1];
            camera_.pitchDegrees = std::clamp(node.transform.rotation[0], -89.0f, 89.0f);
        }

        void SyncSimulatedSceneNodesFromPhysics()
        {
            if (!physics_.IsInitialized())
            {
                return;
            }

            for (std::size_t index = 0; index < sceneNodes_.size(); ++index)
            {
                SceneNodeState& node = sceneNodes_[index];
                if (!IsPhysicsConfigurableNodeKind(node.kind) || !node.physics.simulate)
                {
                    continue;
                }

                TransformState physicsTransform = node.transform;
                if (physics_.TryGetSceneBodyTransform(static_cast<int>(index), physicsTransform))
                {
                    node.transform.position = physicsTransform.position;
                    node.transform.rotation = physicsTransform.rotation;
                }
            }
        }

        void ApplySceneNodeToRuntime(int index)
        {
            if (!IsValidSceneNodeIndex(index))
            {
                return;
            }

            const SceneNodeState& node = sceneNodes_[static_cast<std::size_t>(index)];
            if (IsPhysicsConfigurableNodeKind(node.kind) && node.physics.simulate)
            {
                physics_.SetSceneBodyTransform(index, node.transform);
            }
        }

        void SyncRuntimeSceneNodes()
        {
            SyncCameraNodeFromCameraState();
            if (viewportMode_ == ViewportMode::Play)
            {
                SyncSimulatedSceneNodesFromPhysics();
            }
        }

        bool SupportsPositionEditing(const SceneNodeState& node) const
        {
            if (viewportMode_ == ViewportMode::Play)
            {
                return false;
            }

            return node.kind == SceneNodeKind::EditorCamera
                || node.kind == SceneNodeKind::SceneCamera
                || node.kind == SceneNodeKind::DynamicBox
                || node.kind == SceneNodeKind::StaticBox
                || node.kind == SceneNodeKind::StaticMesh
                || node.kind == SceneNodeKind::DirectionalLight
                || node.kind == SceneNodeKind::PointLight
                || node.kind == SceneNodeKind::PostProcessVolume;
        }

        bool SupportsRotationEditing(const SceneNodeState& node) const
        {
            return viewportMode_ == ViewportMode::Edit
                && (node.kind == SceneNodeKind::EditorCamera
                    || node.kind == SceneNodeKind::SceneCamera
                    || node.kind == SceneNodeKind::DynamicBox
                    || node.kind == SceneNodeKind::StaticBox
                    || node.kind == SceneNodeKind::StaticMesh
                    || node.kind == SceneNodeKind::DirectionalLight);
        }

        bool SupportsScaleEditing(const SceneNodeState& node) const
        {
            return viewportMode_ == ViewportMode::Edit && (
                node.kind == SceneNodeKind::DynamicBox
                || node.kind == SceneNodeKind::StaticBox
                || node.kind == SceneNodeKind::StaticMesh
                || node.kind == SceneNodeKind::PostProcessVolume);
        }

        Vec3f SceneNodeWorldPosition(int index, const SceneNodeState& node) const
        {
            if (IsPhysicsConfigurableNodeKind(node.kind) && node.physics.simulate && viewportMode_ == ViewportMode::Play)
            {
                TransformState physicsTransform = node.transform;
                if (physics_.TryGetSceneBodyTransform(index, physicsTransform))
                {
                    return Vec3f{ physicsTransform.position[0], physicsTransform.position[1], physicsTransform.position[2] };
                }
            }

            return Vec3f{ node.transform.position[0], node.transform.position[1], node.transform.position[2] };
        }

        bool ComputeSceneNodeScreenBounds(
            const SceneNodeState& node,
            const TransformState& transform,
            const Mat4f& viewProj,
            const ImVec2& canvasPos,
            const ImVec2& canvasSize,
            ImVec2& outMin,
            ImVec2& outMax) const
        {
            const Mat4f modelMatrix = ComposeTransform(transform);
            float minX = FLT_MAX;
            float minY = FLT_MAX;
            float maxX = -FLT_MAX;
            float maxY = -FLT_MAX;
            bool anyProjectedPoint = false;

            auto projectPoint = [&](const Vec3f& localPoint)
                {
                    const Vec3f worldPoint = ExtractPoint3(TransformPoint(localPoint, modelMatrix));
                    ImVec2 screenPoint{};
                    if (!ProjectToViewport(worldPoint, viewProj, canvasPos, canvasSize, screenPoint))
                    {
                        return;
                    }

                    anyProjectedPoint = true;
                    minX = std::min(minX, screenPoint.x);
                    minY = std::min(minY, screenPoint.y);
                    maxX = std::max(maxX, screenPoint.x);
                    maxY = std::max(maxY, screenPoint.y);
                };

            switch (node.kind)
            {
            case SceneNodeKind::PhysicsFloor:
            case SceneNodeKind::DynamicBox:
            case SceneNodeKind::StaticBox:
            case SceneNodeKind::PostProcessVolume:
                for (const Vec3f& corner : kUnitCubeCorners)
                {
                    projectPoint(corner);
                }
                break;
            case SceneNodeKind::StaticMesh:
            {
                Bounds3f meshBounds{};
                if (renderer_.TryGetMeshLocalBounds(currentProject_.ContentPath(), node.assetPath, meshBounds) && meshBounds.valid)
                {
                    for (const Vec3f& corner : BoundsCorners(meshBounds))
                    {
                        projectPoint(corner);
                    }
                }
                else
                {
                    for (const Vec3f& corner : kUnitCubeCorners)
                    {
                        projectPoint(corner);
                    }
                }
                break;
            }
            case SceneNodeKind::SceneCamera:
                for (const Vec3f& point : kCameraGlyphLocalPoints)
                {
                    projectPoint(point);
                }
                break;
            case SceneNodeKind::DirectionalLight:
                projectPoint(Vec3f{ 0.0f, 0.0f, 0.0f });
                projectPoint(Vec3f{ 0.0f, 0.0f, 1.8f });
                break;
            case SceneNodeKind::PointLight:
            {
                const float radius = std::clamp(node.light.range * 0.08f, 0.25f, 1.4f);
                projectPoint(Vec3f{ -radius, 0.0f, 0.0f });
                projectPoint(Vec3f{ radius, 0.0f, 0.0f });
                projectPoint(Vec3f{ 0.0f, -radius, 0.0f });
                projectPoint(Vec3f{ 0.0f, radius, 0.0f });
                projectPoint(Vec3f{ 0.0f, 0.0f, -radius });
                projectPoint(Vec3f{ 0.0f, 0.0f, radius });
                break;
            }
            case SceneNodeKind::SkyAtmosphere:
            case SceneNodeKind::SkyLight:
                projectPoint(Vec3f{ -0.8f, 0.0f, 0.0f });
                projectPoint(Vec3f{ 0.8f, 0.0f, 0.0f });
                projectPoint(Vec3f{ 0.0f, -0.8f, 0.0f });
                projectPoint(Vec3f{ 0.0f, 0.8f, 0.0f });
                break;
            default:
                break;
            }

            if (!anyProjectedPoint)
            {
                return false;
            }

            float padding = 12.0f;
            switch (node.kind)
            {
            case SceneNodeKind::DynamicBox:
                padding = 16.0f;
                break;
            case SceneNodeKind::SceneCamera:
                padding = 14.0f;
                break;
            case SceneNodeKind::StaticBox:
            case SceneNodeKind::StaticMesh:
                padding = 16.0f;
                break;
            case SceneNodeKind::DirectionalLight:
            case SceneNodeKind::PointLight:
            case SceneNodeKind::SkyAtmosphere:
            case SceneNodeKind::SkyLight:
            case SceneNodeKind::PostProcessVolume:
                padding = 18.0f;
                break;
            case SceneNodeKind::PhysicsFloor:
                padding = 10.0f;
                break;
            }

            outMin = ImVec2(minX - padding, minY - padding);
            outMax = ImVec2(maxX + padding, maxY + padding);
            return true;
        }

        TransformState SceneNodeDisplayTransform(int index, const SceneNodeState& node) const
        {
            TransformState transform = node.transform;
            if (IsPhysicsConfigurableNodeKind(node.kind) && node.physics.simulate && viewportMode_ == ViewportMode::Play)
            {
                TransformState physicsTransform = transform;
                if (physics_.TryGetSceneBodyTransform(index, physicsTransform))
                {
                    transform.position = physicsTransform.position;
                    transform.rotation = physicsTransform.rotation;
                }
            }
            return transform;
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
                break;
            case SceneNodeKind::DynamicBox:
            {
                const auto it = std::find_if(sceneNodes_.begin(), sceneNodes_.end(),
                    [&node](const SceneNodeState& candidate)
                    {
                        return &candidate == &node;
                    });
                if (it != sceneNodes_.end())
                {
                    ApplySceneNodeToRuntime(static_cast<int>(std::distance(sceneNodes_.begin(), it)));
                }
                break;
            }
            case SceneNodeKind::PhysicsFloor:
            default:
                break;
            }
        }

        void SetViewportMode(ViewportMode mode)
        {
            if (viewportMode_ == mode)
            {
                return;
            }

            if (mode == ViewportMode::Edit)
            {
                SyncSimulatedSceneNodesFromPhysics();
                physics_.ClearSceneBodies();
            }

            viewportMode_ = mode;
            simulationPaused_ = false;
            MarkProjectDirty();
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
            if (viewportMode_ != ViewportMode::Play)
            {
                playSessionTransformBackup_.clear();
                playSessionTransformBackup_.reserve(sceneNodes_.size());
                for (const SceneNodeState& node : sceneNodes_)
                {
                    playSessionTransformBackup_.push_back(node.transform);
                }
                EnsureMeshCollisionSettingsLoadedForScene();
                physics_.RebuildSceneBodies(sceneNodes_, currentProject_.ContentPath(), meshCollisionSettings_);
                SetViewportMode(ViewportMode::Play);
            }

            simulationPaused_ = false;
            MarkProjectDirty();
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

        void StopSimulation()
        {
            if (viewportMode_ != ViewportMode::Play)
            {
                return;
            }

            viewportMode_ = ViewportMode::Edit;
            simulationPaused_ = false;
            if (playSessionTransformBackup_.size() == sceneNodes_.size())
            {
                for (std::size_t index = 0; index < sceneNodes_.size(); ++index)
                {
                    sceneNodes_[index].transform = playSessionTransformBackup_[index];
                }
            }
            playSessionTransformBackup_.clear();
            physics_.ClearSceneBodies();
            MarkProjectDirty();
        }

        std::size_t SelectedSceneNodeCount() const
        {
            std::size_t count = 0;
            for (std::size_t i = 0; i < selectedSceneNodes_.size(); ++i)
            {
                if (selectedSceneNodes_[i] && IsUserFacingSceneNodeIndex(static_cast<int>(i)))
                {
                    ++count;
                }
            }
            return count;
        }

        bool IsCtrlModifierDown() const
        {
            return (GetAsyncKeyState(VK_LCONTROL) & 0x8000) != 0 || (GetAsyncKeyState(VK_RCONTROL) & 0x8000) != 0;
        }

        bool IsShiftModifierDown() const
        {
            return (GetAsyncKeyState(VK_LSHIFT) & 0x8000) != 0 || (GetAsyncKeyState(VK_RSHIFT) & 0x8000) != 0;
        }

        ImGuizmo::OPERATION CurrentImGuizmoOperation() const
        {
            switch (gizmoMode_)
            {
            case GizmoMode::Translate:
                return ImGuizmo::TRANSLATE;
            case GizmoMode::Rotate:
                return ImGuizmo::ROTATE;
            case GizmoMode::Scale:
                return ImGuizmo::SCALE;
            default:
                return ImGuizmo::TRANSLATE;
            }
        }

        void UpdateViewportGizmoHotkeys(bool viewportHovered)
        {
            if (!viewportHovered || viewportCameraActive_ || viewportMode_ == ViewportMode::Play)
            {
                return;
            }

            ImGuiIO& io = ImGui::GetIO();
            if (IsCtrlModifierDown() || io.WantTextInput)
            {
                return;
            }

            if (ImGui::IsKeyPressed(ImGuiKey_W, false) && gizmoMode_ != GizmoMode::Translate)
            {
                gizmoMode_ = GizmoMode::Translate;
                MarkProjectDirty();
            }
            if (ImGui::IsKeyPressed(ImGuiKey_R, false) && gizmoMode_ != GizmoMode::Rotate)
            {
                gizmoMode_ = GizmoMode::Rotate;
                MarkProjectDirty();
            }
            if (ImGui::IsKeyPressed(ImGuiKey_S, false) && gizmoMode_ != GizmoMode::Scale)
            {
                gizmoMode_ = GizmoMode::Scale;
                MarkProjectDirty();
            }
        }

        void UpdateStaticMeshEditorGizmoHotkeys(bool previewHovered)
        {
            if (!previewHovered || staticMeshPreviewCameraActive_)
            {
                return;
            }

            ImGuiIO& io = ImGui::GetIO();
            if (IsCtrlModifierDown() || io.WantTextInput)
            {
                return;
            }

            if (ImGui::IsKeyPressed(ImGuiKey_W, false) && gizmoMode_ != GizmoMode::Translate)
            {
                gizmoMode_ = GizmoMode::Translate;
                MarkProjectDirty();
            }
            if (ImGui::IsKeyPressed(ImGuiKey_R, false) && gizmoMode_ != GizmoMode::Rotate)
            {
                gizmoMode_ = GizmoMode::Rotate;
                MarkProjectDirty();
            }
            if (ImGui::IsKeyPressed(ImGuiKey_S, false) && gizmoMode_ != GizmoMode::Scale)
            {
                gizmoMode_ = GizmoMode::Scale;
                MarkProjectDirty();
            }
        }

        int PickSceneNodeFromViewportClick(const ImVec2& canvasPos, const ImVec2& canvasSize, const ImVec2& clickPosition)
        {
            if (canvasSize.x <= 1.0f || canvasSize.y <= 1.0f
                || clickPosition.x < canvasPos.x || clickPosition.y < canvasPos.y
                || clickPosition.x > canvasPos.x + canvasSize.x || clickPosition.y > canvasPos.y + canvasSize.y)
            {
                return -1;
            }

            const Vec3f cameraPosition{ camera_.position[0], camera_.position[1], camera_.position[2] };
            const Vec3f cameraForward = GetCameraForward(camera_.yawDegrees, camera_.pitchDegrees);
            const Mat4f viewMatrix = LookAtLH(cameraPosition, cameraPosition + cameraForward, Vec3f{ 0.0f, 1.0f, 0.0f });
            const Mat4f projectionMatrix = PerspectiveFovLH(65.0f, std::max(0.001f, canvasSize.x) / std::max(0.001f, canvasSize.y), 0.1f, 500.0f);
            const Mat4f viewProj = Multiply(projectionMatrix, viewMatrix);
            const Mat4f inverseViewProj = InverseMatrix(viewProj);

            const float ndcX = ((clickPosition.x - canvasPos.x) / canvasSize.x) * 2.0f - 1.0f;
            const float ndcY = (1.0f - ((clickPosition.y - canvasPos.y) / canvasSize.y)) * 2.0f - 1.0f;

            Vec3f nearPoint{};
            Vec3f farPoint{};
            if (!TryExtractHomogeneousPoint3(TransformPoint(Vec3f{ ndcX, ndcY, 0.0f }, inverseViewProj), nearPoint)
                || !TryExtractHomogeneousPoint3(TransformPoint(Vec3f{ ndcX, ndcY, 1.0f }, inverseViewProj), farPoint))
            {
                return -1;
            }

            const Vec3f rayOriginWorld = cameraPosition;
            const Vec3f rayDirectionWorld = Normalize(farPoint - nearPoint);
            if (LengthSquared(rayDirectionWorld) <= 0.000001f)
            {
                return -1;
            }

            Bounds3f unitCubeBounds{};
            for (const Vec3f& corner : kUnitCubeCorners)
            {
                ExpandBounds(unitCubeBounds, corner);
            }

            int bestIndex = -1;
            float bestDistanceSquared = FLT_MAX;

            auto considerWorldHit = [&](int nodeIndex, const Vec3f& worldHit)
                {
                    const float distanceSquared = LengthSquared(worldHit - rayOriginWorld);
                    if (distanceSquared < bestDistanceSquared)
                    {
                        bestDistanceSquared = distanceSquared;
                        bestIndex = nodeIndex;
                    }
                };

            auto makeLocalRay = [&](const Mat4f& inverseModel, Vec3f& outOrigin, Vec3f& outDirection) -> bool
                {
                    if (!TryExtractHomogeneousPoint3(TransformPoint(rayOriginWorld, inverseModel), outOrigin))
                    {
                        return false;
                    }

                    outDirection = Normalize(TransformVector(rayDirectionWorld, inverseModel));
                    return LengthSquared(outDirection) > 0.000001f;
                };

            auto tryRaycastLocalBounds = [&](int nodeIndex, const Mat4f& modelMatrix, const Bounds3f& localBounds)
                {
                    const Mat4f inverseModel = InverseMatrix(modelMatrix);
                    Vec3f rayOriginLocal{};
                    Vec3f rayDirectionLocal{};
                    if (!makeLocalRay(inverseModel, rayOriginLocal, rayDirectionLocal))
                    {
                        return;
                    }

                    float localDistance = 0.0f;
                    if (!RayIntersectsBounds(rayOriginLocal, rayDirectionLocal, localBounds, localDistance))
                    {
                        return;
                    }

                    Vec3f worldHit{};
                    if (TryExtractHomogeneousPoint3(TransformPoint(rayOriginLocal + rayDirectionLocal * localDistance, modelMatrix), worldHit))
                    {
                        considerWorldHit(nodeIndex, worldHit);
                    }
                };

            auto tryPickWireframeBounds = [&](int nodeIndex, const Mat4f& modelMatrix, const Bounds3f& localBounds, float screenThreshold) -> bool
                {
                    const std::array<Vec3f, 8> corners = BoundsCorners(localBounds);
                    std::array<ImVec2, 8> projectedCorners{};
                    std::array<bool, 8> cornerVisible{};
                    std::size_t visibleCornerCount = 0;

                    for (std::size_t cornerIndex = 0; cornerIndex < corners.size(); ++cornerIndex)
                    {
                        const Vec3f worldCorner = ExtractPoint3(TransformPoint(corners[cornerIndex], modelMatrix));
                        if (ProjectToViewport(worldCorner, viewProj, canvasPos, canvasSize, projectedCorners[cornerIndex]))
                        {
                            cornerVisible[cornerIndex] = true;
                            ++visibleCornerCount;
                        }
                    }

                    if (visibleCornerCount < 2)
                    {
                        return false;
                    }

                    const float thresholdSquared = screenThreshold * screenThreshold;
                    for (const auto& edge : kCubeEdges)
                    {
                        const std::size_t startIndex = static_cast<std::size_t>(edge[0]);
                        const std::size_t endIndex = static_cast<std::size_t>(edge[1]);
                        if (!cornerVisible[startIndex] || !cornerVisible[endIndex])
                        {
                            continue;
                        }

                        if (DistanceToSegmentSquared(clickPosition, projectedCorners[startIndex], projectedCorners[endIndex]) <= thresholdSquared)
                        {
                            bestIndex = nodeIndex;
                            return true;
                        }
                    }

                    return false;
                };

            for (std::size_t i = 0; i < sceneNodes_.size(); ++i)
            {
                if (!IsUserFacingSceneNodeIndex(static_cast<int>(i)))
                {
                    continue;
                }

                const SceneNodeState& node = sceneNodes_[i];
                const TransformState transform = SceneNodeDisplayTransform(static_cast<int>(i), node);
                const Mat4f modelMatrix = ComposeTransform(transform);

                if (node.kind == SceneNodeKind::PhysicsFloor
                    || node.kind == SceneNodeKind::DynamicBox
                    || node.kind == SceneNodeKind::StaticBox)
                {
                    tryRaycastLocalBounds(static_cast<int>(i), modelMatrix, unitCubeBounds);
                    continue;
                }

                if (node.kind == SceneNodeKind::PostProcessVolume && showEditorOverlays_)
                {
                    if (tryPickWireframeBounds(static_cast<int>(i), modelMatrix, unitCubeBounds, 10.0f))
                    {
                        return bestIndex;
                    }
                }

                if (node.kind == SceneNodeKind::PostProcessVolume)
                {
                    continue;
                }

                if (node.kind == SceneNodeKind::StaticMesh)
                {
                    const Mat4f inverseModel = InverseMatrix(modelMatrix);
                    Vec3f rayOriginLocal{};
                    Vec3f rayDirectionLocal{};
                    Vec3f hitLocal{};
                    bool shouldTestTriangles = false;
                    if (makeLocalRay(inverseModel, rayOriginLocal, rayDirectionLocal)
                        && !node.assetPath.empty())
                    {
                        shouldTestTriangles = true;

                        Bounds3f meshBounds{};
                        if (renderer_.TryGetMeshLocalBounds(currentProject_.ContentPath(), node.assetPath, meshBounds) && meshBounds.valid)
                        {
                            float localBoundsDistance = 0.0f;
                            shouldTestTriangles = RayIntersectsBounds(rayOriginLocal, rayDirectionLocal, meshBounds, localBoundsDistance);
                            if (shouldTestTriangles)
                            {
                                Vec3f boundsWorldHit{};
                                if (TryExtractHomogeneousPoint3(TransformPoint(rayOriginLocal + rayDirectionLocal * localBoundsDistance, modelMatrix), boundsWorldHit)
                                    && LengthSquared(boundsWorldHit - rayOriginWorld) >= bestDistanceSquared)
                                {
                                    shouldTestTriangles = false;
                                }
                            }
                        }

                        if (shouldTestTriangles
                            && renderer_.TryRaycastMesh(currentProject_.ContentPath(), node.assetPath, rayOriginLocal, rayDirectionLocal, hitLocal))
                        {
                            Vec3f worldHit{};
                            if (TryExtractHomogeneousPoint3(TransformPoint(hitLocal, modelMatrix), worldHit))
                            {
                                considerWorldHit(static_cast<int>(i), worldHit);
                            }
                        }
                    }
                    continue;
                }

                ImVec2 screenCenter{};
                if (!ProjectToViewport(
                    Vec3f{ transform.position[0], transform.position[1], transform.position[2] },
                    viewProj,
                    canvasPos,
                    canvasSize,
                    screenCenter))
                {
                    continue;
                }

                float threshold = 26.0f;
                if (node.kind == SceneNodeKind::PhysicsFloor)
                {
                    threshold = 18.0f;
                }
                else if (node.kind == SceneNodeKind::SceneCamera)
                {
                    threshold = 32.0f;
                }
                else if (node.kind == SceneNodeKind::DynamicBox || node.kind == SceneNodeKind::StaticBox)
                {
                    threshold = 40.0f;
                }
                else if (node.kind == SceneNodeKind::StaticMesh)
                {
                    threshold = 42.0f;
                }
                else if (node.kind == SceneNodeKind::DirectionalLight || node.kind == SceneNodeKind::PointLight)
                {
                    threshold = 34.0f;
                }
                else if (node.kind == SceneNodeKind::SkyAtmosphere || node.kind == SceneNodeKind::SkyLight)
                {
                    threshold = 34.0f;
                }

                const float dx = clickPosition.x - screenCenter.x;
                const float dy = clickPosition.y - screenCenter.y;
                const float distance = std::sqrt(dx * dx + dy * dy);
                if (distance <= threshold)
                {
                    considerWorldHit(static_cast<int>(i), Vec3f{ transform.position[0], transform.position[1], transform.position[2] });
                }
            }

            return bestIndex;
        }

        void HandleViewportSelection(const ImVec2& canvasPos, const ImVec2& canvasSize, bool viewportHovered, bool blockSelection)
        {
            if (!viewportHovered || viewportCameraActive_ || blockSelection || (showEditorOverlays_ && (ImGuizmo::IsUsing() || ImGuizmo::IsOver())))
            {
                return;
            }

            if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            {
                return;
            }

            ImGuiIO& io = ImGui::GetIO();
            const bool ctrlDown = IsCtrlModifierDown();
            const bool shiftDown = IsShiftModifierDown();
            const int pickedIndex = PickSceneNodeFromViewportClick(canvasPos, canvasSize, io.MousePos);
            if (pickedIndex < 0)
            {
                if (!ctrlDown && !shiftDown)
                {
                    ClearSceneSelection(true);
                }
                return;
            }

            if (shiftDown)
            {
                AddSceneSelection(pickedIndex, true, true);
                return;
            }

            if (ctrlDown)
            {
                ToggleSceneSelection(pickedIndex);
                return;
            }

            SetSingleSceneSelection(pickedIndex);
        }

        bool DrawViewportImGuizmo(const ImVec2& canvasPos, const ImVec2& canvasSize)
        {
            if (!showEditorOverlays_ || viewportMode_ == ViewportMode::Play || SelectedSceneNodeCount() != 1)
            {
                return false;
            }

            SceneNodeState* node = PrimarySelectedSceneNode();
            if (node == nullptr)
            {
                return false;
            }

            if (!(SupportsPositionEditing(*node) || SupportsRotationEditing(*node) || SupportsScaleEditing(*node)))
            {
                return false;
            }

            // Resolve a valid operation BEFORE touching ImGuizmo state.
            // If the current tool is unsupported for this node, fall back to the
            // first operation the node does support rather than returning false
            // after SetDrawlist/SetRect have already been called.
            ImGuizmo::OPERATION operation = CurrentImGuizmoOperation();
            if (operation == ImGuizmo::TRANSLATE && !SupportsPositionEditing(*node))
            {
                if (SupportsRotationEditing(*node))      operation = ImGuizmo::ROTATE;
                else if (SupportsScaleEditing(*node))    operation = ImGuizmo::SCALE;
                else                                     return false;
            }
            else if (operation == ImGuizmo::ROTATE && !SupportsRotationEditing(*node))
            {
                if (SupportsPositionEditing(*node))      operation = ImGuizmo::TRANSLATE;
                else if (SupportsScaleEditing(*node))    operation = ImGuizmo::SCALE;
                else                                     return false;
            }
            else if (operation == ImGuizmo::SCALE && !SupportsScaleEditing(*node))
            {
                if (SupportsPositionEditing(*node))      operation = ImGuizmo::TRANSLATE;
                else if (SupportsRotationEditing(*node)) operation = ImGuizmo::ROTATE;
                else                                     return false;
            }

            const Vec3f cameraPosition{ camera_.position[0], camera_.position[1], camera_.position[2] };
            const Vec3f cameraForward = GetCameraForward(camera_.yawDegrees, camera_.pitchDegrees);
            const Mat4f viewMatrix = LookAtLH(cameraPosition, cameraPosition + cameraForward, Vec3f{ 0.0f, 1.0f, 0.0f });
            const Mat4f projectionMatrix = PerspectiveFovLH(65.0f, std::max(0.001f, canvasSize.x) / std::max(0.001f, canvasSize.y), 0.1f, 500.0f);
            const TransformState displayTransform = SceneNodeDisplayTransform(PrimarySelectedSceneNodeIndex(), *node);

            float view[16]{};
            float projection[16]{};
            float model[16]{};
            float delta[16]{};
            ToColumnMajorMatrix(viewMatrix, view);
            ToColumnMajorMatrix(projectionMatrix, projection);
            ToColumnMajorMatrix(ComposeTransform(displayTransform), model);

            ImGuizmo::SetOrthographic(false);
            ImGuizmo::SetDrawlist(ImGui::GetWindowDrawList());
            ImGuizmo::SetRect(canvasPos.x, canvasPos.y, canvasSize.x, canvasSize.y);
            ImGuizmo::Enable(true);
            ImGuizmo::AllowAxisFlip(false);

            ImGuizmo::PushID("ViewportGizmo");
            ImGuizmo::Manipulate(view, projection, operation, ImGuizmo::LOCAL, model, delta);
            if (ImGuizmo::IsUsing())
            {
                BeginSceneEditTransaction();
                if (operation == ImGuizmo::ROTATE)
                {
                    float deltaTranslation[3]{};
                    float deltaRotation[3]{};
                    float deltaScale[3]{};
                    ImGuizmo::DecomposeMatrixToComponents(delta, deltaTranslation, deltaRotation, deltaScale);
                    node->transform.rotation[0] = NormalizeDegrees(node->transform.rotation[0] + deltaRotation[0]);
                    node->transform.rotation[1] = NormalizeDegrees(node->transform.rotation[1] + deltaRotation[1]);
                    node->transform.rotation[2] = NormalizeDegrees(node->transform.rotation[2] + deltaRotation[2]);
                }
                else
                {
                    const TransformState newTransform = TransformFromColumnMajorMatrix(model);
                    if (operation == ImGuizmo::TRANSLATE)
                    {
                        node->transform.position = newTransform.position;
                    }
                    else if (operation == ImGuizmo::SCALE)
                    {
                        node->transform.scale[0] = std::max(0.05f, newTransform.scale[0]);
                        node->transform.scale[1] = std::max(0.05f, newTransform.scale[1]);
                        node->transform.scale[2] = std::max(0.05f, newTransform.scale[2]);
                    }
                    else
                    {
                        node->transform = newTransform;
                    }
                }
                if (node->kind == SceneNodeKind::EditorCamera)
                {
                    node->transform.scale = { 1.0f, 1.0f, 1.0f };
                }
                ApplySceneNodeEdits(*node);
                MarkProjectDirty();
            }

            const bool usingGizmo = ImGuizmo::IsUsing();
            ImGuizmo::PopID();
            return usingGizmo;
        }

        bool EnsureDefaultShaderAsset()
        {
            if (!currentProject_.IsValid())
            {
                return false;
            }

            std::error_code ec;
            const std::filesystem::path shaderDirectory = currentProject_.ContentPath() / "Shaders";
            std::filesystem::create_directories(shaderDirectory, ec);
            if (ec)
            {
                return false;
            }

            const std::filesystem::path shaderPath = DefaultShaderAbsolutePath();
            if (std::filesystem::exists(shaderPath))
            {
                return true;
            }

            std::ofstream file(shaderPath, std::ios::trunc);
            if (!file)
            {
                return false;
            }

            file << DefaultPbrShaderTemplate();
            return static_cast<bool>(file);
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

        std::filesystem::path CurrentContentFolderPath() const
        {
            if (!currentProject_.IsValid())
            {
                return {};
            }

            if (contentFolder_.empty())
            {
                return currentProject_.ContentPath();
            }

            return (currentProject_.ContentPath() / std::filesystem::path(contentFolder_)).lexically_normal();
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
            selectedContentItem_ = 0;
            contentSearch_[0] = '\0';
            MarkProjectDirty();
        }

        bool CreateContentFolder(const std::string& folderName)
        {
            if (!currentProject_.IsValid())
            {
                MessageBoxA(hwnd_, "Open a project before creating folders.", "Create Folder", MB_OK | MB_ICONWARNING);
                return false;
            }

            const std::string sanitizedName = SanitizeAssetName(folderName, "New Folder");
            std::error_code ec;
            std::filesystem::create_directories(currentProject_.ContentPath(), ec);
            if (ec)
            {
                MessageBoxA(hwnd_, "Failed to create the Content folder.", "Create Folder", MB_OK | MB_ICONERROR);
                return false;
            }

            const std::filesystem::path parentFolder = CurrentContentFolderPath();
            std::filesystem::create_directories(parentFolder, ec);
            if (ec)
            {
                MessageBoxA(hwnd_, "Failed to create the current folder.", "Create Folder", MB_OK | MB_ICONERROR);
                return false;
            }

            const std::filesystem::path folderPath = MakeUniquePath(parentFolder, sanitizedName);
            std::filesystem::create_directories(folderPath, ec);
            if (ec)
            {
                MessageBoxA(hwnd_, "Failed to create the folder.", "Create Folder", MB_OK | MB_ICONERROR);
                return false;
            }

            assetDatabase_.Refresh();
            contentDrawerOpen_ = true;
            contentFolder_ = folderPath.lexically_relative(currentProject_.ContentPath()).generic_string();
            contentSearch_[0] = '\0';
            saveStatusMessage_ = "Created folder";
            saveStatusTimer_ = 2.0f;
            MarkProjectDirty();
            return true;
        }

        void DrawCreateFolderPopup()
        {
            if (createFolderPopupQueued_)
            {
                ImGui::OpenPopup("##CreateFolderPopup");
                createFolderPopupQueued_ = false;
            }

            if (!ImGui::BeginPopup("##CreateFolderPopup"))
            {
                return;
            }

            ImGui::TextDisabled("Create Folder");
            ImGui::Separator();
            ImGui::TextWrapped("This creates a folder under the current project's Content root.");
            ImGui::Spacing();
            ImGui::SetNextItemWidth(260.0f);
            ImGui::InputText("Name", createFolderName_.data(), createFolderName_.size());
            ImGui::Spacing();
            if (ImGui::Button("Create", ImVec2(120.0f, 0.0f)))
            {
                if (CreateContentFolder(createFolderName_.data()))
                {
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(120.0f, 0.0f)))
            {
                ImGui::CloseCurrentPopup();
            }

            ImGui::EndPopup();
        }

        void DrawCreateShaderPopup()
        {
            if (createShaderPopupQueued_)
            {
                ImGui::OpenPopup("##CreateShaderPopup");
                createShaderPopupQueued_ = false;
            }

            if (!ImGui::BeginPopup("##CreateShaderPopup"))
            {
                return;
            }

            ImGui::TextDisabled("Create HLSL Material Shader");
            ImGui::Separator();
            ImGui::TextWrapped("This writes a new .hlsl file under Content/Shaders. After creation, pick it from a mesh's Shader dropdown.");
            ImGui::Spacing();
            ImGui::SetNextItemWidth(260.0f);
            ImGui::InputText("Name", createShaderName_.data(), createShaderName_.size());
            ImGui::Spacing();
            if (ImGui::Button("Create", ImVec2(120.0f, 0.0f)))
            {
                CreateShaderAsset(createShaderName_.data());
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(120.0f, 0.0f)))
            {
                ImGui::CloseCurrentPopup();
            }

            ImGui::EndPopup();
        }

        bool DrawShaderPathSelector(std::string& shaderPath, const char* label, const char* comboId, bool recordSceneUndo)
        {
            bool changed = false;
            const std::string engineDefaultPreview = std::string("Engine Default (") + DefaultShaderRelativePath() + ")";
            const char* preview = shaderPath.empty() ? engineDefaultPreview.c_str() : shaderPath.c_str();

            ImGui::TextUnformatted(label);
            if (DrawInspectorDefaultReset(comboId, shaderPath == DefaultShaderRelativePath()))
            {
                if (recordSceneUndo)
                {
                    BeginSceneEditTransaction();
                }
                shaderPath = DefaultShaderRelativePath();
                MarkProjectDirty();
                changed = true;
            }
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::BeginCombo(comboId, preview))
            {
                ImGui::TextDisabled("Search and select a material shader from the current project's Content folder.");
                ImGui::SetNextItemWidth(-FLT_MIN);
                const std::string searchId = std::string(comboId) + "Search";
                ImGui::InputTextWithHint(searchId.c_str(), "Search material shaders", shaderSearch_.data(), shaderSearch_.size());
                ImGui::Separator();

                std::vector<std::pair<std::string, std::string>> shaderAssets;
                const std::string queryLower = ToLowerAsciiCopy(shaderSearch_.data());
                auto addShaderAsset = [&](const std::string& relativePath, const std::string& fileName)
                    {
                        const auto duplicate = std::find_if(shaderAssets.begin(), shaderAssets.end(), [&](const auto& item)
                            {
                                return item.first == relativePath;
                            });
                        if (duplicate == shaderAssets.end())
                        {
                            shaderAssets.emplace_back(relativePath, fileName);
                        }
                    };

                assetDatabase_.VisitEntries([&](const Neo::Core::AssetRecord& asset, std::size_t)
                    {
                        if (asset.type != "Shader")
                        {
                            return;
                        }

                        if (!queryLower.empty() && asset.searchKeyLower.find(queryLower) == std::string::npos)
                        {
                            return;
                        }

                        addShaderAsset(asset.relativePath, asset.fileName);
                    });

                const std::string defaultShaderPath = DefaultShaderRelativePath();
                const std::string defaultShaderSearchKey = ToLowerAsciiCopy(defaultShaderPath + " DefaultPbr.hlsl");
                if ((queryLower.empty() || defaultShaderSearchKey.find(queryLower) != std::string::npos)
                    && currentProject_.IsValid()
                    && std::filesystem::exists(DefaultShaderAbsolutePath()))
                {
                    addShaderAsset(defaultShaderPath, "DefaultPbr.hlsl");
                }

                if (shaderAssets.empty())
                {
                    ImGui::TextDisabled("No material shader assets found.");
                    ImGui::TextWrapped("Use the Content Drawer to create a shader first.");
                }
                else
                {
                    if (ImGui::Selectable(engineDefaultPreview.c_str(), shaderPath.empty()))
                    {
                        if (recordSceneUndo)
                        {
                            BeginSceneEditTransaction();
                        }
                        shaderPath.clear();
                        MarkProjectDirty();
                        changed = true;
                    }

                    for (const auto& shaderAsset : shaderAssets)
                    {
                        const std::string& assetShaderPath = shaderAsset.first;
                        const std::string& shaderFileName = shaderAsset.second;
                        const bool selected = shaderPath == assetShaderPath;
                        std::string itemLabel = shaderFileName;
                        if (assetShaderPath != shaderFileName)
                        {
                            itemLabel += "  [";
                            itemLabel += assetShaderPath;
                            itemLabel += "]";
                        }

                        if (ImGui::Selectable(itemLabel.c_str(), selected))
                        {
                            if (recordSceneUndo)
                            {
                                BeginSceneEditTransaction();
                            }
                            shaderPath = assetShaderPath;
                            MarkProjectDirty();
                            changed = true;
                        }
                    }
                }

                ImGui::EndCombo();
            }

            if (ImGui::Button("Create Material Shader"))
            {
                OpenCreateShaderPopup();
            }
            ImGui::SameLine();
            ImGui::TextDisabled("Stored under Content/Shaders.");
            DrawCreateShaderPopup();
            return changed;
        }

        bool DrawMaterialShaderSelector(SceneNodeState& node)
        {
            return DrawShaderPathSelector(node.material.shaderPath, "Material Shader", "##MaterialShader", true);
        }

        const char* TextureSemanticLabel(TextureSemantic semantic) const
        {
            switch (semantic)
            {
            case TextureSemantic::BaseColor:
                return "Base Color Texture";
            case TextureSemantic::Normal:
                return "Normal Texture";
            case TextureSemantic::Metallic:
                return "Metallic Texture";
            case TextureSemantic::Roughness:
                return "Roughness Texture";
            case TextureSemantic::Specular:
            default:
                return "Specular Texture";
            }
        }

        std::string& EditableMaterialTexturePath(MaterialState& material, TextureSemantic semantic) const
        {
            switch (semantic)
            {
            case TextureSemantic::BaseColor:
                return material.baseColorTexture;
            case TextureSemantic::Normal:
                return material.normalTexture;
            case TextureSemantic::Metallic:
                return material.metallicTexture;
            case TextureSemantic::Roughness:
                return material.roughnessTexture;
            case TextureSemantic::Specular:
            default:
                return material.specularTexture;
            }
        }

        bool DrawMaterialTextureSelector(SceneNodeState& node, TextureSemantic semantic)
        {
            bool changed = false;
            std::string& selectedTexture = EditableMaterialTexturePath(node.material, semantic);
            const char* label = TextureSemanticLabel(semantic);
            const char* preview = selectedTexture.empty() ? "<auto>" : selectedTexture.c_str();

            ImGui::TextUnformatted(label);
            if (DrawInspectorDefaultReset(label, selectedTexture.empty()))
            {
                BeginSceneEditTransaction();
                selectedTexture.clear();
                MarkProjectDirty();
                changed = true;
            }
            ImGui::SetNextItemWidth(-1.0f);
            std::string comboId = std::string("##") + label;
            if (ImGui::BeginCombo(comboId.c_str(), preview))
            {
                ImGui::TextDisabled("Pick any texture from this project's Content folder. <auto> uses shader-folder or imported mesh defaults.");
                ImGui::Separator();
                if (ImGui::Selectable("<auto>", selectedTexture.empty()))
                {
                    BeginSceneEditTransaction();
                    selectedTexture.clear();
                    MarkProjectDirty();
                    changed = true;
                }

                std::vector<std::pair<std::string, std::string>> textureAssets;
                assetDatabase_.VisitEntries([&](const Neo::Core::AssetRecord& asset, std::size_t)
                    {
                        if (asset.type != "Texture")
                        {
                            return;
                        }

                        textureAssets.emplace_back(asset.relativePath, asset.fileName);
                    });

                std::sort(textureAssets.begin(), textureAssets.end(), [](const auto& left, const auto& right)
                    {
                        return ToLowerAsciiCopy(left.first) < ToLowerAsciiCopy(right.first);
                    });

                for (const auto& textureAsset : textureAssets)
                {
                    const std::string& texturePath = textureAsset.first;
                    const bool selected = selectedTexture == texturePath;
                    std::string itemLabel = textureAsset.second;
                    if (texturePath != textureAsset.second)
                    {
                        itemLabel += "  [";
                        itemLabel += texturePath;
                        itemLabel += "]";
                    }

                    if (ImGui::Selectable(itemLabel.c_str(), selected))
                    {
                        BeginSceneEditTransaction();
                        selectedTexture = texturePath;
                        QueueTextureCompression((currentProject_.ContentPath() / std::filesystem::path(selectedTexture)).lexically_normal());
                        MarkProjectDirty();
                        changed = true;
                    }
                    if (selected)
                    {
                        ImGui::SetItemDefaultFocus();
                    }
                }

                ImGui::EndCombo();
            }

            return changed;
        }

        void DrawHlslMaterialTextureSlot(TextureSemantic semantic) const
        {
            const char* label = TextureSemanticLabel(semantic);
            char value[] = "HLSL";

            ImGui::TextUnformatted(label);
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::BeginDisabled();
            const std::string inputId = std::string("##") + label + "HLSL";
            ImGui::InputText(inputId.c_str(), value, static_cast<std::size_t>(std::size(value)), ImGuiInputTextFlags_ReadOnly);
            ImGui::EndDisabled();
        }

        bool DrawMaterialControls(SceneNodeState& node)
        {
            bool changed = false;
            ImGui::Spacing();
            ImGui::TextDisabled("Material");
            ImGui::SameLine();
            if (ImGui::SmallButton("Reset All##Material") && !MaterialStateIsDefault(node.material))
            {
                BeginSceneEditTransaction();
                node.material = DefaultMaterialState();
                MarkProjectDirty();
                changed = true;
            }
            ImGui::Separator();
            changed = DrawMaterialShaderSelector(node) || changed;
            ImGui::Spacing();
            ImGui::TextDisabled("Texture Bindings");
            if (!node.material.shaderPath.empty())
            {
                DrawHlslMaterialTextureSlot(TextureSemantic::BaseColor);
                DrawHlslMaterialTextureSlot(TextureSemantic::Normal);
                DrawHlslMaterialTextureSlot(TextureSemantic::Metallic);
                DrawHlslMaterialTextureSlot(TextureSemantic::Roughness);
                DrawHlslMaterialTextureSlot(TextureSemantic::Specular);
            }
            else
            {
                changed = DrawMaterialTextureSelector(node, TextureSemantic::BaseColor) || changed;
                changed = DrawMaterialTextureSelector(node, TextureSemantic::Normal) || changed;
                changed = DrawMaterialTextureSelector(node, TextureSemantic::Metallic) || changed;
                changed = DrawMaterialTextureSelector(node, TextureSemantic::Roughness) || changed;
                changed = DrawMaterialTextureSelector(node, TextureSemantic::Specular) || changed;
            }

            return changed;
        }

        void ApplyPhysicsInspectorChange(int nodeIndex, bool rebuildBodies)
        {
            if (viewportMode_ == ViewportMode::Play)
            {
                if (rebuildBodies)
                {
                    EnsureMeshCollisionSettingsLoadedForScene();
                    physics_.RebuildSceneBodies(sceneNodes_, currentProject_.ContentPath(), meshCollisionSettings_);
                }
                else if (IsValidSceneNodeIndex(nodeIndex))
                {
                    const SceneNodeState& node = sceneNodes_[static_cast<std::size_t>(nodeIndex)];
                    physics_.ApplySceneBodyPhysics(nodeIndex, node.physics);
                }
            }
            else
            {
                BeginSceneEditTransaction();
            }

            MarkProjectDirty();
        }

        bool DrawInspectorInputFloat(const char* label, const char* id, float* value, float step, float fastStep, const char* format)
        {
            ImGui::TextUnformatted(label);
            ImGui::SetNextItemWidth(-1.0f);
            return ImGui::InputFloat(id, value, step, fastStep, format);
        }

        bool DrawInspectorInputFloat3(const char* label, const char* id, float* values, const char* format)
        {
            ImGui::TextUnformatted(label);
            ImGui::SetNextItemWidth(-1.0f);
            return ImGui::InputFloat3(id, values, format);
        }

        bool DrawInspectorColor3(const char* label, const char* id, float* values)
        {
            ImGui::TextUnformatted(label);
            ImGui::SetNextItemWidth(-1.0f);
            return ImGui::ColorEdit3(id, values);
        }

        bool DrawMobilityPhysicsControls(SceneNodeState& node, int nodeIndex)
        {
            if (!IsPhysicsConfigurableNodeKind(node.kind))
            {
                return false;
            }

            bool changed = false;
            ImGui::Spacing();
            ImGui::TextDisabled("Mobility");
            if (DrawInspectorDefaultReset("Mobility", node.mobility == DefaultMobility(node.kind)))
            {
                node.mobility = DefaultMobility(node.kind);
                ApplyPhysicsInspectorChange(nodeIndex, true);
                changed = true;
            }
            ImGui::Separator();
            ImGui::BeginDisabled(viewportMode_ == ViewportMode::Play);
            if (ImGui::BeginCombo("##Mobility", NodeMobilityLabel(node.mobility)))
            {
                for (int option = 0; option < 2; ++option)
                {
                    const NodeMobility mobility = static_cast<NodeMobility>(option);
                    const bool selected = node.mobility == mobility;
                    if (ImGui::Selectable(NodeMobilityLabel(mobility), selected))
                    {
                        if (!selected)
                        {
                            ApplyPhysicsInspectorChange(nodeIndex, true);
                            node.mobility = mobility;
                            changed = true;
                        }
                    }
                    if (selected)
                    {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }

            ImGui::Spacing();
            ImGui::TextDisabled("Physics");
            ImGui::SameLine();
            if (ImGui::SmallButton("Reset All##Physics") && !PhysicsStateIsDefault(node.physics, node.kind))
            {
                node.physics = DefaultPhysicsState(node.kind);
                ApplyPhysicsInspectorChange(nodeIndex, true);
                changed = true;
            }
            ImGui::Separator();
            if (ImGui::Checkbox("Simulate Physics", &node.physics.simulate))
            {
                ApplyPhysicsInspectorChange(nodeIndex, true);
                changed = true;
            }
            if (DrawInspectorDefaultReset("PhysicsSimulate", node.physics.simulate == DefaultPhysicsState(node.kind).simulate))
            {
                node.physics.simulate = DefaultPhysicsState(node.kind).simulate;
                ApplyPhysicsInspectorChange(nodeIndex, true);
                changed = true;
            }

            ImGui::BeginDisabled(!node.physics.simulate);
            ImGui::TextUnformatted("Mass");
            if (DrawInspectorDefaultReset("PhysicsMass", InspectorFloatIsDefault(node.physics.mass, DefaultPhysicsState(node.kind).mass)))
            {
                node.physics.mass = DefaultPhysicsState(node.kind).mass;
                ApplyPhysicsInspectorChange(nodeIndex, false);
                changed = true;
            }
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::InputFloat("##PhysicsMass", &node.physics.mass, 0.05f, 1.0f, "%.3f"))
            {
                ApplyPhysicsInspectorChange(nodeIndex, false);
                changed = true;
            }
            ImGui::TextUnformatted("Friction");
            if (DrawInspectorDefaultReset("PhysicsFriction", InspectorFloatIsDefault(node.physics.friction, DefaultPhysicsState(node.kind).friction)))
            {
                node.physics.friction = DefaultPhysicsState(node.kind).friction;
                ApplyPhysicsInspectorChange(nodeIndex, false);
                changed = true;
            }
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::InputFloat("##PhysicsFriction", &node.physics.friction, 0.05f, 1.0f, "%.3f"))
            {
                ApplyPhysicsInspectorChange(nodeIndex, false);
                changed = true;
            }
            ImGui::TextUnformatted("Restitution");
            if (DrawInspectorDefaultReset("PhysicsRestitution", InspectorFloatIsDefault(node.physics.restitution, DefaultPhysicsState(node.kind).restitution)))
            {
                node.physics.restitution = DefaultPhysicsState(node.kind).restitution;
                ApplyPhysicsInspectorChange(nodeIndex, false);
                changed = true;
            }
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::InputFloat("##PhysicsRestitution", &node.physics.restitution, 0.05f, 1.0f, "%.3f"))
            {
                ApplyPhysicsInspectorChange(nodeIndex, false);
                changed = true;
            }
            ImGui::TextUnformatted("Linear Damping");
            if (DrawInspectorDefaultReset("PhysicsLinearDamping", InspectorFloatIsDefault(node.physics.linearDamping, DefaultPhysicsState(node.kind).linearDamping)))
            {
                node.physics.linearDamping = DefaultPhysicsState(node.kind).linearDamping;
                ApplyPhysicsInspectorChange(nodeIndex, false);
                changed = true;
            }
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::InputFloat("##PhysicsLinearDamping", &node.physics.linearDamping, 0.005f, 0.1f, "%.3f"))
            {
                ApplyPhysicsInspectorChange(nodeIndex, false);
                changed = true;
            }
            ImGui::TextUnformatted("Angular Damping");
            if (DrawInspectorDefaultReset("PhysicsAngularDamping", InspectorFloatIsDefault(node.physics.angularDamping, DefaultPhysicsState(node.kind).angularDamping)))
            {
                node.physics.angularDamping = DefaultPhysicsState(node.kind).angularDamping;
                ApplyPhysicsInspectorChange(nodeIndex, false);
                changed = true;
            }
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::InputFloat("##PhysicsAngularDamping", &node.physics.angularDamping, 0.005f, 0.1f, "%.3f"))
            {
                ApplyPhysicsInspectorChange(nodeIndex, false);
                changed = true;
            }
            ImGui::EndDisabled();
            ImGui::EndDisabled();

            return changed;
        }

        bool CreateShaderAsset(const std::string& shaderName)
        {
            if (!currentProject_.IsValid() || shaderName.empty())
            {
                return false;
            }

            std::string sanitizedName = shaderName;
            for (char& ch : sanitizedName)
            {
                if (!(std::isalnum(static_cast<unsigned char>(ch)) != 0 || ch == '_' || ch == '-'))
                {
                    ch = '_';
                }
            }

            std::error_code ec;
            const std::filesystem::path shaderDirectory = currentProject_.ContentPath() / "Shaders";
            std::filesystem::create_directories(shaderDirectory, ec);
            if (ec)
            {
                return false;
            }

            const std::filesystem::path fileName = sanitizedName + ".hlsl";
            const std::filesystem::path shaderPath = MakeUniquePath(shaderDirectory, fileName);
            std::ofstream file(shaderPath, std::ios::trunc);
            if (!file)
            {
                return false;
            }

            file << DefaultPbrShaderTemplate();
            const bool success = static_cast<bool>(file);
            if (success)
            {
                assetDatabase_.Refresh();
                contentDrawerOpen_ = true;
                contentFolder_ = "Shaders";
                std::snprintf(contentSearch_.data(), contentSearch_.size(), "%s", sanitizedName.c_str());
                std::snprintf(shaderSearch_.data(), shaderSearch_.size(), "%s", sanitizedName.c_str());
                saveStatusMessage_ = "Created shader";
                saveStatusTimer_ = 2.0f;
                MarkProjectDirty();
            }
            return success;
        }

        void QueueTextureCompression(const std::filesystem::path& texturePath)
        {
            if (!IsSourceTextureAssetPath(texturePath))
            {
                return;
            }

            const std::filesystem::path optimizedPath = OptimizedTexturePathForSource(texturePath);
            std::error_code ec;
            if (std::filesystem::exists(optimizedPath, ec) && !ec)
            {
                const std::filesystem::file_time_type sourceWriteTime = std::filesystem::last_write_time(texturePath, ec);
                if (ec)
                {
                    ec.clear();
                }
                const std::filesystem::file_time_type optimizedWriteTime = std::filesystem::last_write_time(optimizedPath, ec);
                if (ec)
                {
                    ec.clear();
                }

                UINT ddsWidth = 0;
                UINT ddsHeight = 0;
                UINT ddsMipCount = 0;
                const bool hasValidMipChain = ReadDdsDxt1Header(optimizedPath, ddsWidth, ddsHeight, ddsMipCount)
                    && ddsMipCount >= ExpectedMipCount(ddsWidth, ddsHeight);
                if (hasValidMipChain && optimizedWriteTime >= sourceWriteTime)
                {
                    return;
                }
            }

            if (!textureCompressionActive_ && textureCompressionQueue_.empty())
            {
                textureCompressionCompleted_ = 0;
                textureCompressionTotal_ = 0;
            }

            const std::filesystem::path normalizedPath = texturePath.lexically_normal();
            const auto duplicate = std::find(textureCompressionQueue_.begin(), textureCompressionQueue_.end(), normalizedPath);
            if (duplicate != textureCompressionQueue_.end())
            {
                return;
            }

            textureCompressionQueue_.push_back(normalizedPath);
            textureCompressionTotal_ = textureCompressionCompleted_ + textureCompressionQueue_.size();
            textureCompressionActive_ = true;
            textureCompressionError_.clear();
        }

        void QueueExistingProjectTexturesForCompression()
        {
            if (!currentProject_.IsValid())
            {
                return;
            }

            std::error_code ec;
            const std::filesystem::path contentRoot = currentProject_.ContentPath();
            if (!std::filesystem::exists(contentRoot, ec) || !std::filesystem::is_directory(contentRoot, ec))
            {
                return;
            }

            for (std::filesystem::recursive_directory_iterator it(contentRoot, std::filesystem::directory_options::skip_permission_denied, ec), end;
                it != end && !ec;
                it.increment(ec))
            {
                const std::filesystem::directory_entry& entry = *it;
                if (!entry.is_regular_file(ec) || ec)
                {
                    ec.clear();
                    continue;
                }

                QueueTextureCompression(entry.path());
            }
        }

        void ProcessTextureCompressionQueue()
        {
            if (textureCompressionQueue_.empty())
            {
                if (textureCompressionActive_)
                {
                    textureCompressionActive_ = false;
                    textureCompressionCurrent_.clear();
                    assetDatabase_.Refresh();
                    saveStatusMessage_ = textureCompressionError_.empty() ? "Texture compression complete" : textureCompressionError_;
                    saveStatusTimer_ = 3.0f;
                }
                return;
            }

            const std::filesystem::path sourcePath = textureCompressionQueue_.front();
            textureCompressionQueue_.erase(textureCompressionQueue_.begin());
            textureCompressionCurrent_ = sourcePath.filename().generic_string();
            std::filesystem::path optimizedPath;
            std::string errorMessage;
            if (!BuildDxt1Texture(sourcePath, optimizedPath, errorMessage))
            {
                textureCompressionError_ = errorMessage.empty() ? "Texture compression failed" : errorMessage;
            }
            else
            {
                renderer_.InvalidateTexture(optimizedPath);
            }
            ++textureCompressionCompleted_;

            if (textureCompressionQueue_.empty())
            {
                textureCompressionActive_ = false;
                textureCompressionCurrent_.clear();
                assetDatabase_.Refresh();
                saveStatusMessage_ = textureCompressionError_.empty() ? "Texture compression complete" : textureCompressionError_;
                saveStatusTimer_ = 3.0f;
            }
        }

        void QueueMeshNativeConversion(const std::filesystem::path& sourcePath)
        {
            if (!IsSourceMeshAssetPath(sourcePath))
            {
                return;
            }

            const std::filesystem::path nativePath = NativeMeshPathForSource(sourcePath).lexically_normal();
            std::error_code ec;
            const auto sourceWriteTime = std::filesystem::last_write_time(sourcePath, ec);
            const bool sourceTimeValid = !ec;
            if (!ec && std::filesystem::exists(nativePath, ec) && !ec)
            {
                const auto nativeWriteTime = std::filesystem::last_write_time(nativePath, ec);
                if (!ec
                    && nativeWriteTime >= sourceWriteTime
                    && Neo::Assets::IsOptimizedNativeModel(nativePath))
                {
                    return;
                }
            }
            else if (!sourceTimeValid)
            {
                ec.clear();
            }

            if (!meshConversionActive_ && meshConversionQueue_.empty())
            {
                meshConversionCompleted_ = 0;
                meshConversionTotal_ = 0;
            }

            const std::filesystem::path normalizedPath = sourcePath.lexically_normal();
            const auto duplicate = std::find(meshConversionQueue_.begin(), meshConversionQueue_.end(), normalizedPath);
            if (duplicate != meshConversionQueue_.end())
            {
                return;
            }

            meshConversionQueue_.push_back(normalizedPath);
            meshConversionTotal_ = meshConversionCompleted_ + meshConversionQueue_.size();
            meshConversionActive_ = true;
            meshConversionError_.clear();
        }

        void QueueExistingProjectMeshesForConversion()
        {
            if (!currentProject_.IsValid())
            {
                return;
            }

            std::error_code ec;
            const std::filesystem::path contentRoot = currentProject_.ContentPath();
            if (!std::filesystem::exists(contentRoot, ec) || !std::filesystem::is_directory(contentRoot, ec))
            {
                return;
            }

            for (std::filesystem::recursive_directory_iterator it(contentRoot, std::filesystem::directory_options::skip_permission_denied, ec), end;
                it != end && !ec;
                it.increment(ec))
            {
                const std::filesystem::directory_entry& entry = *it;
                if (!entry.is_regular_file(ec) || ec)
                {
                    ec.clear();
                    continue;
                }

                QueueMeshNativeConversion(entry.path());
            }
        }

        void ProcessMeshConversionQueue()
        {
            if (meshConversionQueue_.empty())
            {
                if (meshConversionActive_)
                {
                    meshConversionActive_ = false;
                    meshConversionCurrent_.clear();
                    assetDatabase_.Refresh();
                    saveStatusMessage_ = meshConversionError_.empty() ? "Mesh conversion complete" : meshConversionError_;
                    saveStatusTimer_ = 3.0f;
                }
                return;
            }

            const std::filesystem::path sourcePath = meshConversionQueue_.front();
            meshConversionQueue_.erase(meshConversionQueue_.begin());
            meshConversionCurrent_ = sourcePath.filename().generic_string();

            const std::filesystem::path nativePath = NativeMeshPathForSource(sourcePath).lexically_normal();
            std::string errorMessage;
            if (!Neo::Assets::ConvertToNativeModel(sourcePath, nativePath, errorMessage))
            {
                meshConversionError_ = errorMessage.empty() ? "Mesh conversion failed" : errorMessage;
            }
            else
            {
                renderer_.InvalidateMesh(sourcePath);
                renderer_.InvalidateMesh(nativePath);
            }

            ++meshConversionCompleted_;
            if (meshConversionQueue_.empty())
            {
                meshConversionActive_ = false;
                meshConversionCurrent_.clear();
                assetDatabase_.Refresh();
                saveStatusMessage_ = meshConversionError_.empty() ? "Mesh conversion complete" : meshConversionError_;
                saveStatusTimer_ = 3.0f;
            }
        }

        bool ExportAssetToFolder(const Neo::Core::AssetRecord& asset)
        {
            if (asset.path.empty() || !std::filesystem::is_regular_file(asset.path))
            {
                MessageBoxA(hwnd_, "The selected asset file is missing.", "Export Asset", MB_OK | MB_ICONWARNING);
                return false;
            }

            std::filesystem::path destinationFolder;
            if (!PickFolderDialog(hwnd_, destinationFolder))
            {
                return false;
            }

            std::error_code ec;
            std::filesystem::create_directories(destinationFolder, ec);
            if (ec)
            {
                MessageBoxA(hwnd_, "Failed to open the export destination.", "Export Asset", MB_OK | MB_ICONERROR);
                return false;
            }

            const std::filesystem::path destination = MakeUniquePath(destinationFolder, asset.path.filename());
            std::filesystem::copy_file(asset.path, destination, std::filesystem::copy_options::overwrite_existing, ec);
            if (ec)
            {
                MessageBoxA(hwnd_, "Failed to export the selected asset.", "Export Asset", MB_OK | MB_ICONERROR);
                return false;
            }

            saveStatusMessage_ = "Exported asset";
            saveStatusTimer_ = 2.0f;
            return true;
        }

        bool ImportFilesIntoProject()
        {
            if (!currentProject_.IsValid())
            {
                MessageBoxA(hwnd_, "Open a project before importing files.", "Import Files", MB_OK | MB_ICONWARNING);
                return false;
            }

            std::vector<std::filesystem::path> sourceFiles;
            if (!PickFilesDialog(hwnd_, sourceFiles))
            {
                return false;
            }

            std::error_code ec;
            const std::filesystem::path importDirectory = CurrentContentFolderPath();
            std::filesystem::create_directories(importDirectory, ec);
            if (ec)
            {
                MessageBoxA(hwnd_, "Failed to create the current Content folder.", "Import Files", MB_OK | MB_ICONERROR);
                return false;
            }

            std::size_t importedCount = 0;
            for (const std::filesystem::path& sourcePath : sourceFiles)
            {
                if (!std::filesystem::is_regular_file(sourcePath))
                {
                    continue;
                }

                const std::filesystem::path destination = MakeUniquePath(importDirectory, sourcePath.filename());
                std::filesystem::copy_file(sourcePath, destination, std::filesystem::copy_options::overwrite_existing, ec);
                if (!ec)
                {
                    ++importedCount;
                    QueueTextureCompression(destination);

                    if (IsSourceMeshAssetPath(sourcePath))
                    {
                        QueueMeshNativeConversion(destination);

                        std::string dependencyError;
                        const std::vector<std::filesystem::path> dependencies = Neo::Assets::CollectReferencedTexturePaths(sourcePath, dependencyError);
                        for (const std::filesystem::path& dependencyPath : dependencies)
                        {
                            if (!std::filesystem::is_regular_file(dependencyPath))
                            {
                                continue;
                            }

                            const std::filesystem::path dependencyDestination = MakeUniquePath(importDirectory, dependencyPath.filename());
                            std::error_code dependencyEc;
                            std::filesystem::copy_file(dependencyPath, dependencyDestination, std::filesystem::copy_options::overwrite_existing, dependencyEc);
                            if (!dependencyEc)
                            {
                                ++importedCount;
                                QueueTextureCompression(dependencyDestination);
                            }
                        }
                    }
                }
            }

            if (importedCount == 0)
            {
                saveStatusMessage_ = "No files imported";
                saveStatusTimer_ = 2.0f;
                return false;
            }

            assetDatabase_.Refresh();
            MarkProjectDirty();
            saveStatusMessage_ = "Imported files";
            saveStatusTimer_ = 2.0f;
            return true;
        }

        bool DeleteProjectFromLauncher(const std::filesystem::path& projectPath)
        {
            if (projectPath.empty())
            {
                return false;
            }

            const std::string projectLabel = projectPath.filename().generic_string();
            const std::string message = "Delete project " + projectLabel + "?\n\nThis will remove the project folder from disk.";

            const int response = MessageBoxA(hwnd_, message.c_str(), "Delete Project", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
            if (response != IDYES)
            {
                return false;
            }

            std::error_code ec;
            const std::uintmax_t removedCount = std::filesystem::remove_all(projectPath, ec);
            if (ec)
            {
                const std::string errorText = "Failed to delete project folder:\n" + projectPath.generic_string();
                MessageBoxA(hwnd_, errorText.c_str(), "Delete Project Failed", MB_OK | MB_ICONERROR);
                return false;
            }

            recentProjects_.erase(std::remove(recentProjects_.begin(), recentProjects_.end(), projectPath), recentProjects_.end());
            SaveRecentProjects();

            if (currentProject_.IsValid() && currentProject_.RootPath() == projectPath)
            {
                currentProject_ = Neo::Core::Project{};
                projectDirty_ = false;
                saveStatusMessage_.clear();
                mode_ = AppMode::Launcher;
            }

            UpdateWindowTitle();
            (void)removedCount;
            return true;
        }

        bool BrowseForFolderDialog(std::filesystem::path& outPath)
        {
            return PickFolderDialog(hwnd_, outPath);
        }

        std::filesystem::path ResolveAssetRoot() const
        {
            const std::filesystem::path contentRoot("Content");
            if (std::filesystem::exists(contentRoot))
            {
                return contentRoot;
            }

            const std::filesystem::path demoRoot("third_party/JoltPhysics/Assets");
            if (std::filesystem::exists(demoRoot))
            {
                return demoRoot;
            }

            return contentRoot;
        }

