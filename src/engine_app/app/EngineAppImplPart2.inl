        void BuildUi(float deltaSeconds)
        {
            ImGuizmo::BeginFrame();

            if (saveStatusTimer_ > 0.0f)
            {
                saveStatusTimer_ = std::max(0.0f, saveStatusTimer_ - deltaSeconds);
            }

            if (mode_ == AppMode::Launcher)
            {
                DrawLauncherWindow(deltaSeconds);
                return;
            }

            if (mode_ == AppMode::Loading)
            {
                UpdateProjectLoading(deltaSeconds);
                DrawProjectLoadingScreen();
                return;
            }

            SyncRuntimeSceneNodes();
            ProcessMeshConversionQueue();
            ProcessTextureCompressionQueue();

            HandleEditorShortcuts();
            const float drawerOpenTarget = contentDrawerOpen_ ? 1.0f : 0.0f;
            const float drawerLerpAmount = std::clamp(deltaSeconds * 14.0f, 0.0f, 1.0f);
            contentDrawerAnimation_ += (drawerOpenTarget - contentDrawerAnimation_) * drawerLerpAmount;

            const ImGuiViewport* viewport = ImGui::GetMainViewport();
            const ImVec2 rootPos = viewport->WorkPos;
            const ImVec2 rootSize = viewport->WorkSize;

            const float drawerTargetHeight = contentDrawerOpen_ ? 320.0f : 28.0f;
            const float drawerHeight = 28.0f + (drawerTargetHeight - 28.0f) * contentDrawerAnimation_;
            const float contentHeight = std::max(rootSize.y - drawerHeight, 200.0f);

            BeginEditorDockHost(rootPos, ImVec2(rootSize.x, contentHeight), viewport->ID);
            DrawViewportWindow(deltaSeconds);
            DrawStaticMeshEditorWindow(deltaSeconds);
            if (mode_ == AppMode::Launcher)
            {
                return;
            }
            DrawInspectorWindow();
            DrawOutlinerWindow();

            DrawContentDrawer(ImVec2(rootPos.x, rootPos.y + contentHeight), ImVec2(rootSize.x, drawerHeight));
            DrawTextureCompressionOverlay();
            DrawMeshConversionOverlay();
            EndSceneEditTransactionIfIdle();
            EndStaticMeshEditorEditTransactionIfIdle();

            if (showDemoWindow_)
            {
                ImGui::ShowDemoWindow(&showDemoWindow_);
            }
        }

        void HandleEditorShortcuts()
        {
            const ImGuiIO& io = ImGui::GetIO();
            const bool ctrlDown = IsCtrlModifierDown();
            if (ctrlDown && ImGui::IsKeyPressed(ImGuiKey_Space, false))
            {
                contentDrawerOpen_ = !contentDrawerOpen_;
                MarkProjectDirty();
            }

            if (ctrlDown && ImGui::IsKeyPressed(ImGuiKey_S, false))
            {
                SaveAll();
            }

            if (ctrlDown && ImGui::IsKeyPressed(ImGuiKey_Z, false))
            {
                UndoMostRecentEditorChange();
            }

            if (!io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_G, false))
            {
                showEditorOverlays_ = !showEditorOverlays_;
            }

            if (!io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Delete, false))
            {
                DeleteSelectedSceneNodes();
            }
        }

        void DrawLauncherWindow(float deltaSeconds)
        {
            (void)deltaSeconds;

            const ImGuiViewport* viewport = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos(viewport->WorkPos);
            ImGui::SetNextWindowSize(viewport->WorkSize);

            constexpr ImGuiWindowFlags launcherFlags =
                ImGuiWindowFlags_NoTitleBar |
                ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoMove |
                ImGuiWindowFlags_NoCollapse |
                ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_NoBringToFrontOnFocus |
                ImGuiWindowFlags_NoNavFocus;

            ImGui::Begin("##LauncherRoot", nullptr, launcherFlags);
            const ImVec2 launcherSize = ImGui::GetContentRegionAvail();
            const float sidebarWidth = 240.0f;

            ImGui::BeginChild("##LauncherSidebar", ImVec2(sidebarWidth, 0.0f), true);
            ImGui::TextDisabled("Neo Engine");
            ImGui::Separator();
            if (ImGui::Selectable("Projects", launcherSection_ == LauncherSection::Projects))
            {
                launcherSection_ = LauncherSection::Projects;
            }
            if (ImGui::Selectable("Create Project", launcherSection_ == LauncherSection::CreateProject))
            {
                launcherSection_ = LauncherSection::CreateProject;
            }
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::TextDisabled("Workflow");
            ImGui::TextWrapped("Open recent projects or create a new one from the same launcher.");
            ImGui::EndChild();

            ImGui::SameLine();

            ImGui::BeginChild("##LauncherMain", ImVec2(launcherSize.x - sidebarWidth - 8.0f, 0.0f), true);
            ImGui::TextDisabled("Launcher");
            ImGui::SameLine();
            ImGui::TextWrapped("| Create, open, and manage projects");
            ImGui::Separator();

            if (launcherSection_ == LauncherSection::Projects)
            {
                ImGui::TextDisabled("Projects");
                ImGui::TextWrapped("Open a project from the recent list or browse to a project folder on disk.");
                ImGui::Spacing();

                if (ImGui::Button("Browse Project Folder"))
                {
                    std::filesystem::path picked;
                    if (BrowseForFolderDialog(picked))
                    {
                        std::string pickedText = picked.generic_string();
                        std::snprintf(openProjectPath_.data(), openProjectPath_.size(), "%s", pickedText.c_str());
                        OpenProjectFromLauncher(picked);
                    }
                }

                ImGui::Spacing();
                if (recentProjects_.empty())
                {
                    ImGui::TextDisabled("No recent projects yet.");
                }
                else
                {
                    if (ImGui::BeginTable("##RecentProjectsTable", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp))
                    {
                        ImGui::TableSetupColumn("Project");
                        ImGui::TableSetupColumn("Open", ImGuiTableColumnFlags_WidthFixed, 90.0f);
                        ImGui::TableSetupColumn("Delete", ImGuiTableColumnFlags_WidthFixed, 90.0f);
                        ImGui::TableHeadersRow();

                        for (const std::filesystem::path& projectPath : recentProjects_)
                        {
                            const std::string label = projectPath.generic_string();
                            ImGui::PushID(label.c_str());
                            ImGui::TableNextRow();
                            ImGui::TableSetColumnIndex(0);
                            if (ImGui::Selectable(label.c_str(), false))
                            {
                                OpenProjectFromLauncher(projectPath);
                            }
                            if (ImGui::IsItemHovered())
                            {
                                ImGui::SetTooltip("%s", label.c_str());
                            }

                            ImGui::TableSetColumnIndex(1);
                            if (ImGui::SmallButton("Open"))
                            {
                                OpenProjectFromLauncher(projectPath);
                            }

                            ImGui::TableSetColumnIndex(2);
                            if (ImGui::SmallButton("Delete"))
                            {
                                DeleteProjectFromLauncher(projectPath);
                            }
                            ImGui::PopID();
                        }

                        ImGui::EndTable();
                    }
                }
            }
            else
            {
                ImGui::TextDisabled("Create Project");
                ImGui::TextWrapped("Choose a project name and a folder. The project will be created inside that folder.");
                ImGui::Spacing();
                ImGui::InputText("Project Name", launcherProjectName_.data(), launcherProjectName_.size());
                ImGui::InputText("Project Folder", launcherProjectLocation_.data(), launcherProjectLocation_.size());
                if (ImGui::Button("Browse Location"))
                {
                    std::filesystem::path picked;
                    if (BrowseForFolderDialog(picked))
                    {
                        std::string pickedText = picked.generic_string();
                        std::snprintf(launcherProjectLocation_.data(), launcherProjectLocation_.size(), "%s", pickedText.c_str());
                    }
                }

                ImGui::Spacing();
                if (ImGui::Button("Create Project", ImVec2(-FLT_MIN, 36.0f)))
                {
                    CreateProjectFromLauncher();
                }

                ImGui::Spacing();
                if (launcherProjectLocation_[0] == '\0')
                {
                    ImGui::TextDisabled("Project root: no folder selected yet.");
                    ImGui::TextDisabled("Project file: will be named after the project.");
                }
                else
                {
                    const std::filesystem::path projectRoot = std::filesystem::path(launcherProjectLocation_.data()) / launcherProjectName_.data();
                    const std::filesystem::path projectFile = projectRoot / (std::string(launcherProjectName_.data()) + ".neo-project");
                    ImGui::TextDisabled("Project root:");
                    ImGui::TextWrapped("%s", projectRoot.generic_string().c_str());
                    ImGui::TextDisabled("Project file:");
                    ImGui::TextWrapped("%s", projectFile.generic_string().c_str());
                }
            }

            ImGui::EndChild();
            ImGui::End();
        }

        void DrawProjectLoadingScreen()
        {
            const ImGuiViewport* viewport = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos(viewport->WorkPos);
            ImGui::SetNextWindowSize(viewport->WorkSize);

            constexpr ImGuiWindowFlags loadingFlags =
                ImGuiWindowFlags_NoTitleBar |
                ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoMove |
                ImGuiWindowFlags_NoCollapse |
                ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_NoBringToFrontOnFocus |
                ImGuiWindowFlags_NoNavFocus;

            ImGui::Begin("##ProjectLoadingScreen", nullptr, loadingFlags);

            const ImVec2 available = ImGui::GetContentRegionAvail();
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const ImVec2 panelSize(540.0f, 200.0f);
            const ImVec2 panelPos(
                origin.x + (available.x - panelSize.x) * 0.5f,
                origin.y + (available.y - panelSize.y) * 0.42f);

            ImDrawList* drawList = ImGui::GetWindowDrawList();
            drawList->AddRectFilled(
                viewport->WorkPos,
                ImVec2(viewport->WorkPos.x + viewport->WorkSize.x, viewport->WorkPos.y + viewport->WorkSize.y),
                IM_COL32(8, 11, 16, 255));

            drawList->AddRectFilled(panelPos, ImVec2(panelPos.x + panelSize.x, panelPos.y + panelSize.y), IM_COL32(12, 16, 22, 245), 14.0f);
            drawList->AddRect(panelPos, ImVec2(panelPos.x + panelSize.x, panelPos.y + panelSize.y), IM_COL32(82, 192, 230, 180), 14.0f, 0, 1.25f);

            drawList->AddText(ImVec2(panelPos.x + 24.0f, panelPos.y + 18.0f), IM_COL32(82, 192, 230, 255), "Loading Project");
            drawList->AddText(ImVec2(panelPos.x + 24.0f, panelPos.y + 46.0f), IM_COL32(226, 233, 239, 255), projectLoadMessage_.c_str());

            char percentText[32];
            std::snprintf(percentText, sizeof(percentText), "%.0f%%", projectLoadProgress_ * 100.0f);
            drawList->AddText(ImVec2(panelPos.x + panelSize.x - 84.0f, panelPos.y + 18.0f), IM_COL32(82, 192, 230, 255), percentText);

            ImGui::SetCursorScreenPos(ImVec2(panelPos.x + 24.0f, panelPos.y + 88.0f));
            ImGui::ProgressBar(projectLoadProgress_, ImVec2(panelSize.x - 48.0f, 24.0f));

            ImGui::SetCursorScreenPos(ImVec2(panelPos.x + 24.0f, panelPos.y + 126.0f));
            ImGui::TextDisabled("Current step: %s", projectLoadMessage_.c_str());
            ImGui::SetCursorScreenPos(ImVec2(panelPos.x + 24.0f, panelPos.y + 150.0f));
            if (projectLoadMessage_ == "Compiling shaders" && projectLoadShaderCompileCount_ > 0)
            {
                ImGui::TextDisabled("Warming %zu material shader%s for smooth viewport playback.",
                    projectLoadShaderCompileCount_,
                    projectLoadShaderCompileCount_ == 1 ? "" : "s");
            }
            else
            {
                ImGui::TextDisabled("Please wait while the editor prepares the project.");
            }

            ImGui::End();
        }

        void DrawTextureCompressionOverlay()
        {
            if (!textureCompressionActive_ && textureCompressionQueue_.empty())
            {
                return;
            }

            const ImGuiViewport* viewport = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos(viewport->WorkPos);
            ImGui::SetNextWindowSize(viewport->WorkSize);

            constexpr ImGuiWindowFlags overlayFlags =
                ImGuiWindowFlags_NoTitleBar |
                ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoMove |
                ImGuiWindowFlags_NoCollapse |
                ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_NoBringToFrontOnFocus |
                ImGuiWindowFlags_NoNavFocus |
                ImGuiWindowFlags_NoDocking;

            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.02f, 0.025f, 0.03f, 0.82f));
            ImGui::Begin("##TextureCompressionOverlay", nullptr, overlayFlags);
            ImGui::PopStyleColor();

            const ImVec2 available = ImGui::GetContentRegionAvail();
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const ImVec2 panelSize(560.0f, 170.0f);
            const ImVec2 panelPos(
                origin.x + (available.x - panelSize.x) * 0.5f,
                origin.y + (available.y - panelSize.y) * 0.45f);

            ImDrawList* drawList = ImGui::GetWindowDrawList();
            drawList->AddRectFilled(panelPos, ImVec2(panelPos.x + panelSize.x, panelPos.y + panelSize.y), IM_COL32(12, 16, 22, 245), 14.0f);
            drawList->AddRect(panelPos, ImVec2(panelPos.x + panelSize.x, panelPos.y + panelSize.y), IM_COL32(82, 192, 230, 180), 14.0f, 0, 1.25f);
            drawList->AddText(ImVec2(panelPos.x + 24.0f, panelPos.y + 18.0f), IM_COL32(82, 192, 230, 255), "Compressing Textures");
            drawList->AddText(ImVec2(panelPos.x + 24.0f, panelPos.y + 46.0f), IM_COL32(226, 233, 239, 255), "Building GPU-native DXT assets for lower VRAM and faster sampling.");

            const float progress = textureCompressionTotal_ > 0
                ? std::clamp(static_cast<float>(textureCompressionCompleted_) / static_cast<float>(textureCompressionTotal_), 0.0f, 1.0f)
                : 0.0f;
            ImGui::SetCursorScreenPos(ImVec2(panelPos.x + 24.0f, panelPos.y + 84.0f));
            ImGui::ProgressBar(progress, ImVec2(panelSize.x - 48.0f, 24.0f));

            ImGui::SetCursorScreenPos(ImVec2(panelPos.x + 24.0f, panelPos.y + 122.0f));
            ImGui::TextDisabled("Processed %zu / %zu", textureCompressionCompleted_, textureCompressionTotal_);
            if (!textureCompressionCurrent_.empty())
            {
                ImGui::SetCursorScreenPos(ImVec2(panelPos.x + 24.0f, panelPos.y + 144.0f));
                ImGui::TextDisabled("Current: %s", textureCompressionCurrent_.c_str());
            }

            ImGui::End();
        }

        void DrawMeshConversionOverlay()
        {
            if (!meshConversionActive_ && meshConversionQueue_.empty())
            {
                return;
            }

            const ImGuiViewport* viewport = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos(viewport->WorkPos);
            ImGui::SetNextWindowSize(viewport->WorkSize);

            constexpr ImGuiWindowFlags overlayFlags =
                ImGuiWindowFlags_NoTitleBar |
                ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoMove |
                ImGuiWindowFlags_NoCollapse |
                ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_NoBringToFrontOnFocus |
                ImGuiWindowFlags_NoNavFocus |
                ImGuiWindowFlags_NoDocking;

            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.02f, 0.025f, 0.03f, 0.82f));
            ImGui::Begin("##MeshConversionOverlay", nullptr, overlayFlags);
            ImGui::PopStyleColor();

            const ImVec2 available = ImGui::GetContentRegionAvail();
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const ImVec2 panelSize(560.0f, 170.0f);
            const ImVec2 panelPos(
                origin.x + (available.x - panelSize.x) * 0.5f,
                origin.y + (available.y - panelSize.y) * 0.45f);

            ImDrawList* drawList = ImGui::GetWindowDrawList();
            drawList->AddRectFilled(panelPos, ImVec2(panelPos.x + panelSize.x, panelPos.y + panelSize.y), IM_COL32(12, 16, 22, 245), 14.0f);
            drawList->AddRect(panelPos, ImVec2(panelPos.x + panelSize.x, panelPos.y + panelSize.y), IM_COL32(82, 192, 230, 180), 14.0f, 0, 1.25f);
            drawList->AddText(ImVec2(panelPos.x + 24.0f, panelPos.y + 18.0f), IM_COL32(82, 192, 230, 255), "Converting Meshes");
            drawList->AddText(ImVec2(panelPos.x + 24.0f, panelPos.y + 46.0f), IM_COL32(226, 233, 239, 255), "Building native .neo-mesh assets for faster editor, collision, and physics use.");

            const float progress = meshConversionTotal_ > 0
                ? std::clamp(static_cast<float>(meshConversionCompleted_) / static_cast<float>(meshConversionTotal_), 0.0f, 1.0f)
                : 0.0f;
            ImGui::SetCursorScreenPos(ImVec2(panelPos.x + 24.0f, panelPos.y + 84.0f));
            ImGui::ProgressBar(progress, ImVec2(panelSize.x - 48.0f, 24.0f));

            ImGui::SetCursorScreenPos(ImVec2(panelPos.x + 24.0f, panelPos.y + 122.0f));
            ImGui::TextDisabled("Processed %zu / %zu", meshConversionCompleted_, meshConversionTotal_);
            if (!meshConversionCurrent_.empty())
            {
                ImGui::SetCursorScreenPos(ImVec2(panelPos.x + 24.0f, panelPos.y + 144.0f));
                ImGui::TextDisabled("Current: %s", meshConversionCurrent_.c_str());
            }

            ImGui::End();
        }

        void BeginEditorDockHost(const ImVec2& pos, const ImVec2& size, ImGuiID viewportId)
        {
            ImGui::SetNextWindowPos(pos);
            ImGui::SetNextWindowSize(size);
            ImGui::SetNextWindowViewport(viewportId);

            constexpr ImGuiWindowFlags hostFlags =
                ImGuiWindowFlags_NoTitleBar |
                ImGuiWindowFlags_NoCollapse |
                ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoMove |
                ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_NoBringToFrontOnFocus |
                ImGuiWindowFlags_NoNavFocus |
                ImGuiWindowFlags_NoDocking |
                ImGuiWindowFlags_NoBackground;

            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
            ImGui::Begin("##NeoEngineDockHost", nullptr, hostFlags);

            const ImGuiID dockspaceId = ImGui::GetID("NeoEngineDockSpace");
            if (!dockLayoutInitialized_)
            {
                SetupDockLayout(dockspaceId, size);
            }

            ImGui::DockSpace(dockspaceId, ImVec2(0.0f, 0.0f), ImGuiDockNodeFlags_PassthruCentralNode);

            ImGui::PopStyleVar(2);
            ImGui::End();
        }

        void SetupDockLayout(ImGuiID dockspaceId, const ImVec2& size)
        {
            ImGui::DockBuilderRemoveNode(dockspaceId);
            ImGui::DockBuilderAddNode(dockspaceId, ImGuiDockNodeFlags_DockSpace);
            ImGui::DockBuilderSetNodeSize(dockspaceId, size);

            ImGuiID dockMainId = dockspaceId;
            ImGuiID dockRightId = ImGui::DockBuilderSplitNode(dockMainId, ImGuiDir_Right, 0.33f, nullptr, &dockMainId);
            ImGuiID dockOutlinerId = dockRightId;
            ImGuiID dockInspectorId = ImGui::DockBuilderSplitNode(dockRightId, ImGuiDir_Down, 0.45f, nullptr, &dockOutlinerId);

            ImGui::DockBuilderDockWindow("Viewport", dockMainId);
            ImGui::DockBuilderDockWindow("Static Mesh Editor", dockMainId);
            ImGui::DockBuilderDockWindow("Outliner", dockOutlinerId);
            ImGui::DockBuilderDockWindow("Inspector", dockInspectorId);
            ImGui::DockBuilderFinish(dockspaceId);

            viewportDockId_ = dockMainId;
            dockLayoutInitialized_ = true;
        }

        void DrawInspectorWindow()
        {
            ImGui::Begin("Inspector");
            if (ImGui::BeginChild("##InspectorScroll", ImVec2(0.0f, 0.0f), false, ImGuiWindowFlags_AlwaysVerticalScrollbar))
            {
                ImGui::TextDisabled("Selection Details");
                ImGui::Separator();

                SceneNodeState* selectedNode = PrimarySelectedSceneNode();
                if (selectedNode == nullptr)
                {
                    ImGui::TextDisabled("Nothing is selected.");
                    ImGui::Spacing();
                    ImGui::TextWrapped("Click an object in the viewport or outliner to inspect it.");
                    ImGui::TextWrapped("Hold Ctrl to toggle selection. Hold Shift to add more objects.");
                    ImGui::EndChild();
                    ImGui::End();
                    return;
                }

                const std::size_t selectedCount = SelectedSceneNodeCount();
                if (selectedCount > 1)
                {
                    ImGui::Text("%zu objects selected", selectedCount);
                    ImGui::TextDisabled("Primary selection editing is shown below.");
                    ImGui::Separator();
                }

                SceneNodeState& node = *selectedNode;
                const int selectedNodeIndex = PrimarySelectedSceneNodeIndex();
                const TransformState defaultTransform = DefaultInspectorResetTransform(node);
                auto drawResetButton = [](const char* id, const char* label = "Reset") -> bool
                    {
                        ImGui::SameLine();
                        ImGui::PushID(id);
                        const bool clicked = ImGui::SmallButton(label);
                        ImGui::PopID();
                        return clicked;
                    };
                auto drawSectionHeader = [&](const char* title, const char* resetId, auto&& resetAction)
                    {
                        ImGui::TextDisabled("%s", title);
                        if (drawResetButton(resetId, "Reset All"))
                        {
                            BeginSceneEditTransaction();
                            resetAction();
                            ApplySceneNodeEdits(node);
                            MarkProjectDirty();
                        }
                        ImGui::Separator();
                    };
                auto resetNodeProperty = [&](const char* resetId, bool isDefault, auto&& resetAction)
                    {
                        if (DrawInspectorDefaultReset(resetId, isDefault))
                        {
                            BeginSceneEditTransaction();
                            resetAction();
                            ApplySceneNodeEdits(node);
                            MarkProjectDirty();
                        }
                    };
                ImGui::Text("Name: %s", node.name.c_str());
                ImGui::Text("Kind: %s", SceneNodeKindLabel(node.kind));
                ImGui::Text("Session: %s", SimulationStatusLabel());
                ImGui::Text("Tool: %s", GizmoModeLabel(gizmoMode_));
                ImGui::Spacing();

                switch (node.kind)
                {
                case SceneNodeKind::EditorCamera:
                case SceneNodeKind::SceneCamera:
                {
                    drawSectionHeader("Camera", "CameraResetAll", [&]
                        {
                            node.transform = defaultTransform;
                            if (node.kind == SceneNodeKind::EditorCamera)
                            {
                                CameraState camera{};
                                camera_.moveSpeed = camera.moveSpeed;
                                camera_.lookSensitivity = camera.lookSensitivity;
                            }
                        });

                    ImGui::BeginDisabled(viewportMode_ == ViewportMode::Play);
                    ImGui::TextUnformatted("Position");
                    resetNodeProperty("CameraPosition", InspectorFloatArrayIsDefault(node.transform.position, defaultTransform.position), [&] { node.transform.position = defaultTransform.position; });
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::DragFloat3("##CameraPosition", node.transform.position.data(), 0.05f, -10000.0f, 10000.0f, "%.2f"))
                    {
                        BeginSceneEditTransaction();
                        ApplySceneNodeEdits(node);
                        MarkProjectDirty();
                    }

                    std::array<float, 2> cameraAngles{ node.transform.rotation[0], node.transform.rotation[1] };
                    const std::array<float, 2> defaultCameraAngles{ defaultTransform.rotation[0], defaultTransform.rotation[1] };
                    ImGui::TextUnformatted("Pitch / Yaw");
                    resetNodeProperty("CameraAngles", InspectorFloatArrayIsDefault(cameraAngles, defaultCameraAngles), [&]
                        {
                            node.transform.rotation[0] = defaultTransform.rotation[0];
                            node.transform.rotation[1] = defaultTransform.rotation[1];
                        });
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::DragFloat2("##CameraAngles", cameraAngles.data(), 0.25f, -180.0f, 180.0f, "%.1f deg"))
                    {
                        BeginSceneEditTransaction();
                        node.transform.rotation[0] = std::clamp(cameraAngles[0], -89.0f, 89.0f);
                        node.transform.rotation[1] = cameraAngles[1];
                        ApplySceneNodeEdits(node);
                        MarkProjectDirty();
                    }

                    if (node.kind == SceneNodeKind::EditorCamera)
                    {
                        ImGui::TextUnformatted("Movement");
                        resetNodeProperty("CameraSpeed", InspectorFloatIsDefault(camera_.moveSpeed, CameraState{}.moveSpeed), [&]
                            {
                                CameraState camera{};
                                camera_.moveSpeed = camera.moveSpeed;
                            });
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::DragFloat("##CameraSpeed", &camera_.moveSpeed, 0.05f, 0.5f, 40.0f, "%.2f units/s"))
                        {
                            BeginSceneEditTransaction();
                            MarkProjectDirty();
                        }
                        ImGui::TextUnformatted("Look Sensitivity");
                        resetNodeProperty("CameraLook", InspectorFloatIsDefault(camera_.lookSensitivity, CameraState{}.lookSensitivity), [&]
                            {
                                CameraState camera{};
                                camera_.lookSensitivity = camera.lookSensitivity;
                            });
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::DragFloat("##CameraLook", &camera_.lookSensitivity, 0.0025f, 0.02f, 0.75f, "%.3f"))
                        {
                            BeginSceneEditTransaction();
                            MarkProjectDirty();
                        }
                    }
                    ImGui::EndDisabled();
                    break;
                }
                case SceneNodeKind::PhysicsFloor:
                {
                    ImGui::TextDisabled("Legacy Physics Floor Mesh");
                    ImGui::Separator();
                    DrawMaterialControls(node);
                    ImGui::Spacing();
                    ImGui::Separator();
                    ImGui::TextWrapped("This legacy scene node is only a visible mesh now. Physics collision is authored per mesh asset in the Static Mesh Editor.");
                    ImGui::Spacing();
                    ImGui::Text("Center: %.2f, %.2f, %.2f",
                        node.transform.position[0],
                        node.transform.position[1],
                        node.transform.position[2]);
                    ImGui::Text("Scale: %.2f, %.2f, %.2f",
                        node.transform.scale[0],
                        node.transform.scale[1],
                        node.transform.scale[2]);
                    break;
                }
                case SceneNodeKind::DynamicBox:
                case SceneNodeKind::StaticBox:
                {
                    ImGui::TextDisabled("Cube");
                    ImGui::Separator();
                    DrawMaterialControls(node);
                    DrawMobilityPhysicsControls(node, selectedNodeIndex);
                    ImGui::Spacing();
                    drawSectionHeader("Transform", "CubeTransformResetAll", [&]
                        {
                            node.transform = defaultTransform;
                        });

                    ImGui::BeginDisabled(viewportMode_ == ViewportMode::Play);
                    ImGui::TextUnformatted("Position");
                    resetNodeProperty("CubePosition", InspectorFloatArrayIsDefault(node.transform.position, defaultTransform.position), [&] { node.transform.position = defaultTransform.position; });
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::DragFloat3("##DynamicBoxPosition", node.transform.position.data(), 0.05f, -10000.0f, 10000.0f, "%.2f"))
                    {
                        BeginSceneEditTransaction();
                        ApplySceneNodeEdits(node);
                        MarkProjectDirty();
                    }
                    ImGui::TextUnformatted("Rotation");
                    resetNodeProperty("CubeRotation", InspectorFloatArrayIsDefault(node.transform.rotation, defaultTransform.rotation), [&] { node.transform.rotation = defaultTransform.rotation; });
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::DragFloat3("##DynamicBoxRotation", node.transform.rotation.data(), 0.25f, -360.0f, 360.0f, "%.1f deg"))
                    {
                        BeginSceneEditTransaction();
                        ApplySceneNodeEdits(node);
                        MarkProjectDirty();
                    }
                    ImGui::TextUnformatted("Scale");
                    resetNodeProperty("CubeScale", InspectorFloatArrayIsDefault(node.transform.scale, defaultTransform.scale), [&] { node.transform.scale = defaultTransform.scale; });
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::DragFloat3("##DynamicBoxScale", node.transform.scale.data(), 0.02f, 0.05f, 100.0f, "%.2f"))
                    {
                        BeginSceneEditTransaction();
                        node.transform.scale[0] = std::max(0.05f, node.transform.scale[0]);
                        node.transform.scale[1] = std::max(0.05f, node.transform.scale[1]);
                        node.transform.scale[2] = std::max(0.05f, node.transform.scale[2]);
                        ApplySceneNodeEdits(node);
                        MarkProjectDirty();
                    }
                    ImGui::EndDisabled();

                    if (node.physics.simulate)
                    {
                        const int nodeIndex = PrimarySelectedSceneNodeIndex();
                        TransformState physicsTransform = node.transform;
                        const bool hasRuntimeBody = viewportMode_ == ViewportMode::Play
                            && physics_.TryGetSceneBodyTransform(nodeIndex, physicsTransform);
                        const Vec3 boxVelocity = physics_.GetSceneBodyVelocity(nodeIndex);
                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::TextDisabled("Physics Snapshot");
                        ImGui::Text("Runtime: %s", hasRuntimeBody ? "Active" : "Waiting for Play");
                        ImGui::Text("Runtime Position: %.2f, %.2f, %.2f",
                            physicsTransform.position[0],
                            physicsTransform.position[1],
                            physicsTransform.position[2]);
                        ImGui::Text("Velocity: %.2f, %.2f, %.2f",
                            static_cast<double>(boxVelocity.GetX()),
                            static_cast<double>(boxVelocity.GetY()),
                            static_cast<double>(boxVelocity.GetZ()));
                    }
                    break;
                }
                case SceneNodeKind::StaticMesh:
                {
                    ImGui::TextDisabled("Static Mesh");
                    ImGui::Separator();
                    ImGui::Text("Asset: %s", node.assetPath.empty() ? "<unset>" : node.assetPath.c_str());
                    ImGui::Text("Shader: %s", node.material.shaderPath.empty() ? "<unset>" : node.material.shaderPath.c_str());

                    DrawMaterialControls(node);
                    DrawMobilityPhysicsControls(node, selectedNodeIndex);
                    ImGui::Spacing();
                    drawSectionHeader("Transform", "StaticMeshTransformResetAll", [&]
                        {
                            node.transform = defaultTransform;
                    });
                    ImGui::BeginDisabled(viewportMode_ == ViewportMode::Play);
                    ImGui::TextUnformatted("Position");
                    resetNodeProperty("StaticMeshPosition", InspectorFloatArrayIsDefault(node.transform.position, defaultTransform.position), [&] { node.transform.position = defaultTransform.position; });
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::DragFloat3("##StaticMeshPosition", node.transform.position.data(), 0.05f, -10000.0f, 10000.0f, "%.2f"))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    ImGui::TextUnformatted("Rotation");
                    resetNodeProperty("StaticMeshRotation", InspectorFloatArrayIsDefault(node.transform.rotation, defaultTransform.rotation), [&] { node.transform.rotation = defaultTransform.rotation; });
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::DragFloat3("##StaticMeshRotation", node.transform.rotation.data(), 0.25f, -360.0f, 360.0f, "%.1f deg"))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    ImGui::TextUnformatted("Scale");
                    resetNodeProperty("StaticMeshScale", InspectorFloatArrayIsDefault(node.transform.scale, defaultTransform.scale), [&] { node.transform.scale = defaultTransform.scale; });
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::DragFloat3("##StaticMeshScale", node.transform.scale.data(), 0.02f, 0.05f, 100.0f, "%.2f"))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    ImGui::EndDisabled();
                    break;
                }
                case SceneNodeKind::DirectionalLight:
                case SceneNodeKind::PointLight:
                {
                    drawSectionHeader(node.kind == SceneNodeKind::DirectionalLight ? "Directional Light" : "Point Light", "LightResetAll", [&]
                        {
                            node.transform.position = defaultTransform.position;
                            node.transform.rotation = defaultTransform.rotation;
                            node.light = DefaultLightState(node.kind);
                        });
                    ImGui::BeginDisabled(viewportMode_ == ViewportMode::Play);
                    if (node.kind == SceneNodeKind::DirectionalLight)
                    {
                        const LightState defaultLight = DefaultLightState(node.kind);
                        ImGui::TextUnformatted("Rotation");
                        resetNodeProperty("DirectionalLightRotation", InspectorFloatArrayIsDefault(node.transform.rotation, defaultTransform.rotation), [&] { node.transform.rotation = defaultTransform.rotation; });
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::InputFloat3("##DirectionalLightRotation", node.transform.rotation.data(), "%.3f"))
                        {
                            BeginSceneEditTransaction();
                            MarkProjectDirty();
                        }
                        ImGui::TextUnformatted("Specular Softness");
                        resetNodeProperty("DirectionalLightSpecularSoftness", InspectorFloatIsDefault(node.light.sourceRadius, defaultLight.sourceRadius), [&] { node.light.sourceRadius = DefaultLightState(node.kind).sourceRadius; });
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::InputFloat("##DirectionalLightSpecularSoftness", &node.light.sourceRadius, 0.01f, 0.1f, "%.3f"))
                        {
                            BeginSceneEditTransaction();
                            MarkProjectDirty();
                        }
                        ImGui::Spacing();
                        ImGui::TextDisabled("Visible Sun");
                        ImGui::TextUnformatted("Sun Intensity");
                        resetNodeProperty("DirectionalLightSunIntensity", InspectorFloatIsDefault(node.light.sunIntensity, defaultLight.sunIntensity), [&] { node.light.sunIntensity = DefaultLightState(node.kind).sunIntensity; });
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::InputFloat("##DirectionalLightSunIntensity", &node.light.sunIntensity, 0.01f, 0.1f, "%.3f"))
                        {
                            BeginSceneEditTransaction();
                            MarkProjectDirty();
                        }
                        ImGui::TextUnformatted("Sun Size");
                        resetNodeProperty("DirectionalLightSunSize", InspectorFloatIsDefault(node.light.sunSize, defaultLight.sunSize), [&] { node.light.sunSize = DefaultLightState(node.kind).sunSize; });
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::InputFloat("##DirectionalLightSunSize", &node.light.sunSize, 0.00025f, 0.01f, "%.5f"))
                        {
                            BeginSceneEditTransaction();
                            MarkProjectDirty();
                        }
                    }
                    else
                    {
                        const LightState defaultLight = DefaultLightState(node.kind);
                        ImGui::TextUnformatted("Position");
                        resetNodeProperty("PointLightPosition", InspectorFloatArrayIsDefault(node.transform.position, defaultTransform.position), [&] { node.transform.position = defaultTransform.position; });
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::DragFloat3("##PointLightPosition", node.transform.position.data(), 0.05f, -10000.0f, 10000.0f, "%.2f"))
                        {
                            BeginSceneEditTransaction();
                            MarkProjectDirty();
                        }
                        ImGui::TextUnformatted("Range");
                        resetNodeProperty("PointLightRange", InspectorFloatIsDefault(node.light.range, defaultLight.range), [&] { node.light.range = DefaultLightState(node.kind).range; });
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::DragFloat("##PointLightRange", &node.light.range, 0.1f, 0.1f, 1000.0f, "%.2f"))
                        {
                            BeginSceneEditTransaction();
                            MarkProjectDirty();
                        }
                        ImGui::TextUnformatted("Source Radius");
                        resetNodeProperty("PointLightSourceRadius", InspectorFloatIsDefault(node.light.sourceRadius, defaultLight.sourceRadius), [&] { node.light.sourceRadius = DefaultLightState(node.kind).sourceRadius; });
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::DragFloat("##PointLightSourceRadius", &node.light.sourceRadius, 0.01f, 0.01f, 25.0f, "%.2f"))
                        {
                            BeginSceneEditTransaction();
                            MarkProjectDirty();
                        }
                        ImGui::TextUnformatted("Falloff");
                        resetNodeProperty("PointLightFalloff", InspectorFloatIsDefault(node.light.falloff, defaultLight.falloff), [&] { node.light.falloff = DefaultLightState(node.kind).falloff; });
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::DragFloat("##PointLightFalloff", &node.light.falloff, 0.05f, 0.25f, 8.0f, "%.2f"))
                        {
                            BeginSceneEditTransaction();
                            MarkProjectDirty();
                        }
                    }
                    const LightState defaultLight = DefaultLightState(node.kind);
                    ImGui::TextUnformatted("Color");
                    resetNodeProperty("LightColor", InspectorFloatArrayIsDefault(node.light.color, defaultLight.color), [&] { node.light.color = DefaultLightState(node.kind).color; });
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::ColorEdit3("##LightColor", node.light.color.data()))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    ImGui::TextUnformatted("Intensity");
                    resetNodeProperty("LightIntensity", InspectorFloatIsDefault(node.light.intensity, defaultLight.intensity), [&] { node.light.intensity = DefaultLightState(node.kind).intensity; });
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::InputFloat("##LightIntensity", &node.light.intensity, 0.1f, 1.0f, "%.3f"))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    ImGui::TextUnformatted("Diffuse Strength");
                    resetNodeProperty("LightDiffuseStrength", InspectorFloatIsDefault(node.light.diffuseStrength, defaultLight.diffuseStrength), [&] { node.light.diffuseStrength = DefaultLightState(node.kind).diffuseStrength; });
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::InputFloat("##LightDiffuseStrength", &node.light.diffuseStrength, 0.01f, 0.1f, "%.3f"))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    ImGui::TextUnformatted("Specular Strength");
                    resetNodeProperty("LightSpecularStrength", InspectorFloatIsDefault(node.light.specularStrength, defaultLight.specularStrength), [&] { node.light.specularStrength = DefaultLightState(node.kind).specularStrength; });
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::InputFloat("##LightSpecularStrength", &node.light.specularStrength, 0.01f, 0.1f, "%.3f"))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    ImGui::EndDisabled();
                    break;
                }
                case SceneNodeKind::SkyAtmosphere:
                {
                    drawSectionHeader("Sky Atmosphere", "SkyAtmosphereResetAll", [&]
                        {
                            node.light = DefaultLightState(node.kind);
                            node.sky = SkyState{};
                        });
                    ImGui::TextWrapped("Adds a visible environment background only when this node exists. Without it, empty pixels are left as no environment.");
                    ImGui::BeginDisabled(viewportMode_ == ViewportMode::Play);
                    const LightState defaultLight = DefaultLightState(node.kind);
                    const SkyState defaultSky{};
                    ImGui::TextUnformatted("Zenith");
                    resetNodeProperty("SkyAtmosphereZenith", InspectorFloatArrayIsDefault(node.light.color, defaultLight.color), [&] { node.light.color = DefaultLightState(node.kind).color; });
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::ColorEdit3("##SkyAtmosphereZenith", node.light.color.data()))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    ImGui::TextUnformatted("Horizon");
                    resetNodeProperty("SkyAtmosphereHorizon", InspectorFloatArrayIsDefault(node.sky.horizonColor, defaultSky.horizonColor), [&] { node.sky.horizonColor = SkyState{}.horizonColor; });
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::ColorEdit3("##SkyAtmosphereHorizon", node.sky.horizonColor.data()))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    ImGui::TextUnformatted("Ground");
                    resetNodeProperty("SkyAtmosphereGround", InspectorFloatArrayIsDefault(node.sky.groundColor, defaultSky.groundColor), [&] { node.sky.groundColor = SkyState{}.groundColor; });
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::ColorEdit3("##SkyAtmosphereGround", node.sky.groundColor.data()))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    ImGui::TextUnformatted("Intensity");
                    resetNodeProperty("SkyAtmosphereIntensity", InspectorFloatIsDefault(node.light.intensity, defaultLight.intensity), [&] { node.light.intensity = DefaultLightState(node.kind).intensity; });
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::InputFloat("##SkyAtmosphereIntensity", &node.light.intensity, 0.01f, 0.1f, "%.3f"))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    ImGui::TextUnformatted("Density");
                    resetNodeProperty("SkyAtmosphereDensity", InspectorFloatIsDefault(node.sky.density, defaultSky.density), [&] { node.sky.density = SkyState{}.density; });
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::InputFloat("##SkyAtmosphereDensity", &node.sky.density, 0.01f, 0.1f, "%.3f"))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    ImGui::TextUnformatted("Haze");
                    resetNodeProperty("SkyAtmosphereHaze", InspectorFloatIsDefault(node.sky.haze, defaultSky.haze), [&] { node.sky.haze = SkyState{}.haze; });
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::InputFloat("##SkyAtmosphereHaze", &node.sky.haze, 0.01f, 0.1f, "%.3f"))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    ImGui::EndDisabled();
                    break;
                }
                case SceneNodeKind::SkyLight:
                {
                    drawSectionHeader("Sky Light", "SkyLightResetAll", [&]
                        {
                            node.light = DefaultLightState(node.kind);
                            node.sky = SkyState{};
                        });
                    ImGui::TextWrapped("Adds low-cost ambient environment light for PBR materials. It does not draw a sky by itself.");
                    ImGui::BeginDisabled(viewportMode_ == ViewportMode::Play);
                    const LightState defaultLight = DefaultLightState(node.kind);
                    const SkyState defaultSky{};
                    ImGui::TextUnformatted("Color");
                    resetNodeProperty("SkyLightColor", InspectorFloatArrayIsDefault(node.light.color, defaultLight.color), [&] { node.light.color = DefaultLightState(node.kind).color; });
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::ColorEdit3("##SkyLightColor", node.light.color.data()))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    ImGui::TextUnformatted("Ground Color");
                    resetNodeProperty("SkyLightGroundColor", InspectorFloatArrayIsDefault(node.sky.groundColor, defaultSky.groundColor), [&] { node.sky.groundColor = SkyState{}.groundColor; });
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::ColorEdit3("##SkyLightGroundColor", node.sky.groundColor.data()))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    ImGui::TextUnformatted("Intensity");
                    resetNodeProperty("SkyLightIntensity", InspectorFloatIsDefault(node.light.intensity, defaultLight.intensity), [&] { node.light.intensity = DefaultLightState(node.kind).intensity; });
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::InputFloat("##SkyLightIntensity", &node.light.intensity, 0.01f, 0.1f, "%.3f"))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    ImGui::TextUnformatted("Diffuse Strength");
                    resetNodeProperty("SkyLightDiffuseStrength", InspectorFloatIsDefault(node.light.diffuseStrength, defaultLight.diffuseStrength), [&] { node.light.diffuseStrength = DefaultLightState(node.kind).diffuseStrength; });
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::InputFloat("##SkyLightDiffuseStrength", &node.light.diffuseStrength, 0.01f, 0.1f, "%.3f"))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    ImGui::EndDisabled();
                    break;
                }
                case SceneNodeKind::PostProcessVolume:
                {
                    drawSectionHeader("Post Process Volume", "PostProcessResetAll", [&]
                        {
                            node.transform.position = defaultTransform.position;
                            node.transform.scale = defaultTransform.scale;
                            node.postProcess = DefaultPostProcessVolumeState();
                            renderer_.ResetTemporalHistory();
                        });
                    ImGui::TextWrapped("This volume only affects the scene when it is active. Exposure comes from the active volume.");
                    ImGui::BeginDisabled(viewportMode_ == ViewportMode::Play);
                    bool postProcessChanged = false;
                    const PostProcessVolumeState postProcessDefaults = DefaultPostProcessVolumeState();

                    if (ImGui::Checkbox("Unbound", &node.postProcess.unbound))
                    {
                        postProcessChanged = true;
                    }
                    if (DrawInspectorDefaultReset("PostProcessUnbound", node.postProcess.unbound == postProcessDefaults.unbound))
                    {
                        node.postProcess.unbound = postProcessDefaults.unbound;
                        postProcessChanged = true;
                    }

                    if (!node.postProcess.unbound)
                    {
                        ImGui::TextUnformatted("Center");
                        if (DrawInspectorDefaultReset("PostProcessCenter", InspectorFloatArrayIsDefault(node.transform.position, defaultTransform.position)))
                        {
                            node.transform.position = defaultTransform.position;
                            postProcessChanged = true;
                        }
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::DragFloat3("##PostProcessCenter", node.transform.position.data(), 0.05f, -100000.0f, 100000.0f, "%.2f"))
                        {
                            postProcessChanged = true;
                        }

                        ImGui::TextUnformatted("Extent");
                        if (DrawInspectorDefaultReset("PostProcessExtent", InspectorFloatArrayIsDefault(node.transform.scale, defaultTransform.scale)))
                        {
                            node.transform.scale = defaultTransform.scale;
                            postProcessChanged = true;
                        }
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::DragFloat3("##PostProcessExtent", node.transform.scale.data(), 0.05f, 0.01f, 100000.0f, "%.2f"))
                        {
                            postProcessChanged = true;
                        }
                    }

                    ImGui::TextUnformatted("Exposure");
                    if (DrawInspectorDefaultReset("PostProcessExposure", InspectorFloatIsDefault(node.postProcess.exposure, postProcessDefaults.exposure)))
                    {
                        node.postProcess.exposure = postProcessDefaults.exposure;
                        postProcessChanged = true;
                    }
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::DragFloat("##PostProcessExposure", &node.postProcess.exposure, 0.005f, 0.0f, 32.0f, "%.3f"))
                    {
                        postProcessChanged = true;
                    }
                    ImGui::EndDisabled();

                    ImGui::Spacing();
                    ImGui::TextDisabled("TAA");
                    if (drawResetButton("TaaResetAll", "Reset All"))
                    {
                        const PostProcessVolumeState defaults = DefaultPostProcessVolumeState();
                        node.postProcess.taaEnabled = defaults.taaEnabled;
                        node.postProcess.taaAllowLongestVelocityVector = defaults.taaAllowLongestVelocityVector;
                        node.postProcess.taaAllowDepthThreshold = defaults.taaAllowDepthThreshold;
                        node.postProcess.taaAllowVarianceClipping = defaults.taaAllowVarianceClipping;
                        node.postProcess.taaAllowYCoCg = defaults.taaAllowYCoCg;
                        node.postProcess.taaAllowBicubicFilter = defaults.taaAllowBicubicFilter;
                        node.postProcess.taaAllowNeighbourhoodSampling = defaults.taaAllowNeighbourhoodSampling;
                        node.postProcess.taaPreferBlueNoise = defaults.taaPreferBlueNoise;
                        node.postProcess.taaSharpness = defaults.taaSharpness;
                        node.postProcess.taaMinVarianceGamma = defaults.taaMinVarianceGamma;
                        node.postProcess.taaMaxVarianceGamma = defaults.taaMaxVarianceGamma;
                        node.postProcess.taaVarianceIntersectionMaxT = defaults.taaVarianceIntersectionMaxT;
                        node.postProcess.taaDepthDifference = defaults.taaDepthDifference;
                        node.postProcess.taaVelocityRejectionPixels = defaults.taaVelocityRejectionPixels;
                        node.postProcess.taaPreviousDepthBias = defaults.taaPreviousDepthBias;
                        node.postProcess.taaBicubicFilterSharpness = defaults.taaBicubicFilterSharpness;
                        renderer_.ResetTemporalHistory();
                        postProcessChanged = true;
                    }
                    ImGui::Separator();
                    auto showTaaTooltip = [](const char* description)
                        {
                            if (!ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                            {
                                return;
                            }

                            ImGui::BeginTooltip();
                            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32.0f);
                            ImGui::TextUnformatted(description);
                            ImGui::PopTextWrapPos();
                            ImGui::EndTooltip();
                        };

                    auto drawTaaFloat = [&](const char* label, const char* id, float* value, float defaultValue, float speed, float minValue, float maxValue, const char* format, const char* description)
                        {
                            ImGui::TextUnformatted(label);
                            showTaaTooltip(description);
                            if (DrawInspectorDefaultReset(id, InspectorFloatIsDefault(*value, defaultValue)))
                            {
                                *value = defaultValue;
                                renderer_.ResetTemporalHistory();
                                postProcessChanged = true;
                            }
                            ImGui::SetNextItemWidth(-1.0f);
                            if (ImGui::DragFloat(id, value, speed, minValue, maxValue, format))
                            {
                                postProcessChanged = true;
                            }
                            showTaaTooltip(description);
                        };

                    auto drawTaaCheckbox = [&](const char* label, bool* value, bool defaultValue, const char* description)
                        {
                            if (ImGui::Checkbox(label, value))
                            {
                                postProcessChanged = true;
                            }
                            showTaaTooltip(description);
                            if (DrawInspectorDefaultReset(label, *value == defaultValue))
                            {
                                *value = defaultValue;
                                renderer_.ResetTemporalHistory();
                                postProcessChanged = true;
                            }
                        };
                    const PostProcessVolumeState taaDefaults = DefaultPostProcessVolumeState();

                    drawTaaCheckbox(
                        "Enabled",
                        &node.postProcess.taaEnabled,
                        taaDefaults.taaEnabled,
                        "Turns temporal anti-aliasing for this volume on or off. On blends previous frames into the current frame to smooth shimmer and jagged edges. Off renders the current frame directly, which is sharper but can flicker more.");
                    drawTaaFloat(
                        "Sharpness",
                        "##TaaSharpness",
                        &node.postProcess.taaSharpness,
                        taaDefaults.taaSharpness,
                        0.005f,
                        0.0f,
                        1.0f,
                        "%.3f",
                        "Controls the final post-TAA sharpening pass. Increase it for a crisper image after temporal resolve, but too much can add halos or noisy edges. Decrease it for a softer, more stable image. At 0, Neo uses the non-sharpen resolve path.");
                    drawTaaFloat(
                        "Min Variance Gamma",
                        "##TaaMinVarianceGamma",
                        &node.postProcess.taaMinVarianceGamma,
                        taaDefaults.taaMinVarianceGamma,
                        0.005f,
                        0.0f,
                        8.0f,
                        "%.3f",
                        "Controls how tightly history color is clipped while pixels are moving. Increase it to keep more history during motion, which can look smoother but may ghost. Decrease it to reject more history during motion, which reduces trails but can shimmer.");
                    drawTaaFloat(
                        "Max Variance Gamma",
                        "##TaaMaxVarianceGamma",
                        &node.postProcess.taaMaxVarianceGamma,
                        taaDefaults.taaMaxVarianceGamma,
                        0.005f,
                        0.0f,
                        8.0f,
                        "%.3f",
                        "Controls how much history is allowed when pixels are mostly still. Increase it for more stable still images and fewer crawling highlights, but more risk of leftover history. Decrease it for stricter cleanup, but still areas may look noisier.");
                    drawTaaFloat(
                        "Variance Intersection Max T",
                        "##TaaVarianceIntersectionMaxT",
                        &node.postProcess.taaVarianceIntersectionMaxT,
                        taaDefaults.taaVarianceIntersectionMaxT,
                        0.1f,
                        0.0f,
                        1000.0f,
                        "%.2f",
                        "Limits how far history color can travel when variance clipping uses intersection mode. Increase it to preserve more bright history and specular detail. Decrease it to clamp history more aggressively, which can reduce ghosting but may dull highlights.");
                    drawTaaFloat(
                        "Depth Difference",
                        "##TaaDepthDifference",
                        &node.postProcess.taaDepthDifference,
                        taaDefaults.taaDepthDifference,
                        0.0001f,
                        0.0f,
                        0.1f,
                        "%.5f",
                        "Sets how much current and previous depth may disagree before history is treated as unsafe. Increase it to keep history across small depth changes, which is smoother but can smear silhouettes. Decrease it to reject history near edges sooner, which reduces edge ghosts but can flicker.");
                    drawTaaFloat(
                        "Velocity Rejection Pixels",
                        "##TaaVelocityRejectionPixels",
                        &node.postProcess.taaVelocityRejectionPixels,
                        taaDefaults.taaVelocityRejectionPixels,
                        0.5f,
                        1.0f,
                        1024.0f,
                        "%.1f",
                        "Sets the motion speed, in pixels, where history fades out. Increase it to keep history on faster motion, which is smoother but can leave trails. Decrease it to discard history sooner on moving objects, which reduces ghosting but can look more aliased.");
                    drawTaaFloat(
                        "Previous Depth Bias",
                        "##TaaPreviousDepthBias",
                        &node.postProcess.taaPreviousDepthBias,
                        taaDefaults.taaPreviousDepthBias,
                        0.0001f,
                        0.0f,
                        0.1f,
                        "%.5f",
                        "Adds a small tolerance to previous-frame depth checks. Increase it to be more forgiving of tiny depth mismatch, which can improve stability but may keep bad history. Decrease it to make depth rejection stricter, which cleans trails but may expose more shimmer.");
                    drawTaaFloat(
                        "Bicubic Filter Sharpness",
                        "##TaaBicubicFilterSharpness",
                        &node.postProcess.taaBicubicFilterSharpness,
                        taaDefaults.taaBicubicFilterSharpness,
                        0.005f,
                        0.0f,
                        1.0f,
                        "%.3f",
                        "Adjusts the bicubic history filter shape. Increase it for a crisper history sample, but high values can ring around edges. Decrease it for a smoother history sample, but the result may look blurrier.");
                    drawTaaCheckbox(
                        "Allow Longest Velocity Vector",
                        &node.postProcess.taaAllowLongestVelocityVector,
                        taaDefaults.taaAllowLongestVelocityVector,
                        "Controls velocity lookup around edges. On chooses the strongest nearby motion vector, which improves moving-edge cleanup but may add blur. Off uses the current pixel velocity only, which is faster and sharper but can leave edge ghosts.");
                    drawTaaCheckbox(
                        "Allow Depth Threshold",
                        &node.postProcess.taaAllowDepthThreshold,
                        taaDefaults.taaAllowDepthThreshold,
                        "Controls depth-based history rejection. On rejects history when depth no longer matches, which reduces ghosts around silhouettes. Off ignores that depth test, which can be smoother but may smear foreground/background edges.");
                    drawTaaCheckbox(
                        "Allow Variance Clipping",
                        &node.postProcess.taaAllowVarianceClipping,
                        taaDefaults.taaAllowVarianceClipping,
                        "Controls the main anti-ghosting clamp. On clips history color to what the current neighborhood expects, which removes many trails and bright leftovers. Off preserves more history, which may be stable but can ghost badly.");
                    drawTaaCheckbox(
                        "Allow YCoCg",
                        &node.postProcess.taaAllowYCoCg,
                        taaDefaults.taaAllowYCoCg,
                        "Controls the color space used by variance clipping. On clips in YCoCg, which usually handles color/luma changes more cleanly. Off clips in RGB, which can be a bit faster but may shift colors or miss some artifacts.");
                    drawTaaCheckbox(
                        "Allow Bicubic Filter",
                        &node.postProcess.taaAllowBicubicFilter,
                        taaDefaults.taaAllowBicubicFilter,
                        "Controls history texture sampling. On uses bicubic sampling for smoother, higher-quality history reuse. Off uses simpler linear sampling, which is faster but can look blurrier or rougher.");
                    drawTaaCheckbox(
                        "Allow Neighbourhood Sampling",
                        &node.postProcess.taaAllowNeighbourhoodSampling,
                        taaDefaults.taaAllowNeighbourhoodSampling,
                        "Controls fallback color for pixels with no valid history. On blends nearby current pixels, which hides holes and sparkle. Off uses only the current pixel, which is sharper but can reveal more flicker.");
                    drawTaaCheckbox(
                        "Prefer Bluenoise",
                        &node.postProcess.taaPreferBlueNoise,
                        taaDefaults.taaPreferBlueNoise,
                        "Controls the jitter pattern when VRS support is available. On prefers the bluenoise pattern, which can make sampling noise less structured. Off uses the Halton pattern, matching the normal MiniEngine-style TAA sequence.");
                    if (ImGui::Button("Clear TAA History"))
                    {
                        renderer_.ResetTemporalHistory();
                    }
                    showTaaTooltip("Clears the accumulated TAA history. Use this after big tuning changes, camera cuts, or visible stuck trails so the image starts fresh.");

                    if (postProcessChanged)
                    {
                        node.postProcess.exposure = std::max(node.postProcess.exposure, 0.0f);
                        node.postProcess.taaSharpness = std::clamp(node.postProcess.taaSharpness, 0.0f, 1.0f);
                        node.postProcess.taaMinVarianceGamma = std::clamp(node.postProcess.taaMinVarianceGamma, 0.0f, 8.0f);
                        node.postProcess.taaMaxVarianceGamma = std::clamp(node.postProcess.taaMaxVarianceGamma, 0.0f, 8.0f);
                        node.postProcess.taaVarianceIntersectionMaxT = std::clamp(node.postProcess.taaVarianceIntersectionMaxT, 0.0f, 1000.0f);
                        node.postProcess.taaDepthDifference = std::clamp(node.postProcess.taaDepthDifference, 0.0f, 0.1f);
                        node.postProcess.taaVelocityRejectionPixels = std::clamp(node.postProcess.taaVelocityRejectionPixels, 1.0f, 1024.0f);
                        node.postProcess.taaPreviousDepthBias = std::clamp(node.postProcess.taaPreviousDepthBias, 0.0f, 0.1f);
                        node.postProcess.taaBicubicFilterSharpness = std::clamp(node.postProcess.taaBicubicFilterSharpness, 0.0f, 1.0f);
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    break;
                }
                }

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::TextDisabled("Notes");
                ImGui::PushTextWrapPos();
                ImGui::TextWrapped("The outliner shows runtime-backed objects now: camera, static floor, cubes, imported meshes, lights, and sky nodes.");
                ImGui::TextWrapped("Camera controls stay in the viewport: hold RMB and use WASD / Q / E.");
                ImGui::TextWrapped("Use W / R / S or the toolbar buttons to switch translate, rotate, and scale.");
                ImGui::TextWrapped("Multi-selection is supported for selection flow. Transform editing still applies to the primary selection.");
                ImGui::PopTextWrapPos();
            }
            ImGui::EndChild();
            ImGui::End();
        }

        void MarkProjectDirty()
        {
            if (!currentProject_.IsValid())
            {
                return;
            }

            const bool wasDirty = projectDirty_;
            projectDirty_ = true;
            saveStatusMessage_ = "Unsaved changes";
            saveStatusTimer_ = 1.5f;
            if (!wasDirty)
            {
                UpdateWindowTitle();
            }
        }

        void DrawSelectedStaticMeshScreenOutlines(ImDrawList* drawList, const ImVec2& canvasPos, const ImVec2& canvasSize)
        {
            if (drawList == nullptr || canvasSize.x <= 1.0f || canvasSize.y <= 1.0f || !currentProject_.IsValid())
            {
                return;
            }

            if (selectionOutlineCache_.size() != sceneNodes_.size())
            {
                selectionOutlineCache_.assign(sceneNodes_.size(), CachedSelectionOutline{});
            }

            const Vec3f cameraPosition{ camera_.position[0], camera_.position[1], camera_.position[2] };
            const Vec3f cameraForward = GetCameraForward(camera_.yawDegrees, camera_.pitchDegrees);
            const Mat4f viewMatrix = LookAtLH(cameraPosition, cameraPosition + cameraForward, Vec3f{ 0.0f, 1.0f, 0.0f });
            const Mat4f projectionMatrix = PerspectiveFovLH(65.0f, std::max(0.001f, canvasSize.x) / std::max(0.001f, canvasSize.y), 0.1f, 500.0f);
            const Mat4f viewProj = Multiply(projectionMatrix, viewMatrix);

            for (std::size_t index = 0; index < sceneNodes_.size() && index < selectedSceneNodes_.size(); ++index)
            {
                if (!selectedSceneNodes_[index])
                {
                    continue;
                }

                const SceneNodeState& node = sceneNodes_[index];
                if (node.kind != SceneNodeKind::StaticMesh || node.assetPath.empty())
                {
                    continue;
                }

                const TransformState transform = SceneNodeDisplayTransform(static_cast<int>(index), node);
                CachedSelectionOutline& cachedOutline = selectionOutlineCache_[index];
                const bool cacheValid = cachedOutline.valid
                    && cachedOutline.assetPath == node.assetPath
                    && cachedOutline.transform.position == transform.position
                    && cachedOutline.transform.rotation == transform.rotation
                    && cachedOutline.transform.scale == transform.scale
                    && cachedOutline.cameraPosition == camera_.position
                    && cachedOutline.cameraYaw == camera_.yawDegrees
                    && cachedOutline.cameraPitch == camera_.pitchDegrees
                    && cachedOutline.canvasPos.x == canvasPos.x
                    && cachedOutline.canvasPos.y == canvasPos.y
                    && cachedOutline.canvasSize.x == canvasSize.x
                    && cachedOutline.canvasSize.y == canvasSize.y;

                if (!cacheValid)
                {
                    const std::vector<Vec3f>* outlinePoints = nullptr;
                    if (!renderer_.TryGetMeshSelectionOutlinePoints(currentProject_.ContentPath(), node.assetPath, outlinePoints)
                        || outlinePoints == nullptr
                        || outlinePoints->size() < 3)
                    {
                        cachedOutline = CachedSelectionOutline{};
                        continue;
                    }

                    const Mat4f model = ComposeTransform(transform);
                    selectionOutlineProjectedScratch_.clear();
                    selectionOutlineProjectedScratch_.reserve(outlinePoints->size());
                    for (const Vec3f& localPoint : *outlinePoints)
                    {
                        const Vec3f worldPoint = ExtractPoint3(TransformPoint(localPoint, model));
                        ImVec2 screenPoint{};
                        if (ProjectToViewport(worldPoint, viewProj, canvasPos, canvasSize, screenPoint))
                        {
                            selectionOutlineProjectedScratch_.push_back(screenPoint);
                        }
                    }

                    cachedOutline.hull = BuildConvexHull(selectionOutlineProjectedScratch_);
                    cachedOutline.assetPath = node.assetPath;
                    cachedOutline.transform = transform;
                    cachedOutline.cameraPosition = camera_.position;
                    cachedOutline.cameraYaw = camera_.yawDegrees;
                    cachedOutline.cameraPitch = camera_.pitchDegrees;
                    cachedOutline.canvasPos = canvasPos;
                    cachedOutline.canvasSize = canvasSize;
                    cachedOutline.valid = cachedOutline.hull.size() >= 3;
                }

                if (!cachedOutline.valid || cachedOutline.hull.size() < 3)
                {
                    continue;
                }

                constexpr ImU32 shadowColor = IM_COL32(0, 0, 0, 230);
                constexpr ImU32 outerColor = IM_COL32(255, 255, 255, 235);
                constexpr ImU32 outlineColor = IM_COL32(88, 218, 255, 255);
                const std::vector<ImVec2>& hull = cachedOutline.hull;
                for (std::size_t pointIndex = 0; pointIndex < hull.size(); ++pointIndex)
                {
                    const ImVec2& a = hull[pointIndex];
                    const ImVec2& b = hull[(pointIndex + 1) % hull.size()];
                    drawList->AddLine(a, b, shadowColor, 6.0f);
                }
                for (std::size_t pointIndex = 0; pointIndex < hull.size(); ++pointIndex)
                {
                    const ImVec2& a = hull[pointIndex];
                    const ImVec2& b = hull[(pointIndex + 1) % hull.size()];
                    drawList->AddLine(a, b, outerColor, 3.0f);
                }
                for (std::size_t pointIndex = 0; pointIndex < hull.size(); ++pointIndex)
                {
                    const ImVec2& a = hull[pointIndex];
                    const ImVec2& b = hull[(pointIndex + 1) % hull.size()];
                    drawList->AddLine(a, b, outlineColor, 1.6f);
                }
            }
        }

        void DrawViewportWindow(float deltaSeconds)
        {
            const float instantFrameMs = deltaSeconds * 1000.0f;
            const float instantFrameFps = deltaSeconds > 0.000001f ? 1.0f / deltaSeconds : 0.0f;
            const float statsSmoothing = std::clamp(deltaSeconds * 12.0f, 0.0f, 1.0f);
            if (smoothedFrameMs_ <= 0.0f)
            {
                smoothedFrameMs_ = instantFrameMs;
            }
            else
            {
                smoothedFrameMs_ += (instantFrameMs - smoothedFrameMs_) * statsSmoothing;
            }

            if (smoothedFrameFps_ <= 0.0f)
            {
                smoothedFrameFps_ = instantFrameFps;
            }
            else
            {
                smoothedFrameFps_ += (instantFrameFps - smoothedFrameFps_) * statsSmoothing;
            }

            bool requestLauncher = false;
            const bool visible = ImGui::Begin("Viewport");
            if (!visible)
            {
                viewportCameraActive_ = false;
                if (GetCapture() == hwnd_)
                {
                    ReleaseCapture();
                }
                ImGui::End();
                return;
            }
            auto drawToolbarButton = [&](const char* label, bool active, bool enabled, const ImVec2& size)
                {
                    bool pressed = false;
                    if (!enabled)
                    {
                        ImGui::BeginDisabled();
                    }
                    if (active)
                    {
                        ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(50, 112, 148, 255));
                        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(58, 130, 171, 255));
                        ImGui::PushStyleColor(ImGuiCol_ButtonActive, IM_COL32(43, 96, 126, 255));
                    }
                    pressed = ImGui::Button(label, size);
                    if (active)
                    {
                        ImGui::PopStyleColor(3);
                    }
                    if (!enabled)
                    {
                        ImGui::EndDisabled();
                    }
                    return pressed;
                };

            ImGui::TextDisabled("Scene View");
            ImGui::SameLine();
            ImGui::TextDisabled("| %s", SimulationStatusLabel());
            ImGui::SameLine();
            ImGui::TextDisabled("| %s", projectDirty_ ? "Unsaved changes" : "Saved");
            ImGui::Separator();

            ImGui::TextDisabled("Session");
            ImGui::SameLine();
            if (drawToolbarButton("Play", viewportMode_ == ViewportMode::Play && !simulationPaused_, true, ImVec2(68.0f, 0.0f)))
            {
                StartSimulation();
            }
            ImGui::SameLine();
            if (drawToolbarButton("Pause", IsSimulationPaused(), viewportMode_ == ViewportMode::Play, ImVec2(68.0f, 0.0f)))
            {
                PauseSimulation();
            }
            ImGui::SameLine();
            if (drawToolbarButton("Stop", viewportMode_ == ViewportMode::Edit, viewportMode_ == ViewportMode::Play, ImVec2(68.0f, 0.0f)))
            {
                StopSimulation();
            }
            ImGui::SameLine(0.0f, 18.0f);
            ImGui::TextDisabled("Tool");
            ImGui::SameLine();
            if (drawToolbarButton("Translate (W)", gizmoMode_ == GizmoMode::Translate, true, ImVec2(110.0f, 0.0f)))
            {
                gizmoMode_ = GizmoMode::Translate;
                MarkProjectDirty();
            }
            ImGui::SameLine();
            if (drawToolbarButton("Rotate (R)", gizmoMode_ == GizmoMode::Rotate, true, ImVec2(98.0f, 0.0f)))
            {
                gizmoMode_ = GizmoMode::Rotate;
                MarkProjectDirty();
            }
            ImGui::SameLine();
            if (drawToolbarButton("Scale (S)", gizmoMode_ == GizmoMode::Scale, true, ImVec2(92.0f, 0.0f)))
            {
                gizmoMode_ = GizmoMode::Scale;
                MarkProjectDirty();
            }
            ImGui::SameLine(0.0f, 18.0f);
            if (ImGui::Button("Save", ImVec2(64.0f, 0.0f)))
            {
                SaveAll();
            }
            ImGui::SameLine();
            if (ImGui::Button("Stats", ImVec2(64.0f, 0.0f)))
            {
                ImGui::OpenPopup("##ViewportStatsPopup");
            }
            if (ImGui::BeginPopup("##ViewportStatsPopup"))
            {
                ImGui::TextDisabled("Choose a stat to show");
                ImGui::Separator();
                if (ImGui::Selectable("FPS", statsDisplayMode_ == StatsDisplayMode::Fps))
                {
                    if (statsDisplayMode_ != StatsDisplayMode::Fps)
                    {
                        statsDisplayMode_ = StatsDisplayMode::Fps;
                        MarkProjectDirty();
                    }
                }
                if (ImGui::Selectable("ms", statsDisplayMode_ == StatsDisplayMode::Ms))
                {
                    if (statsDisplayMode_ != StatsDisplayMode::Ms)
                    {
                        statsDisplayMode_ = StatsDisplayMode::Ms;
                        MarkProjectDirty();
                    }
                }
                if (ImGui::Selectable("FPS + ms", statsDisplayMode_ == StatsDisplayMode::FpsAndMs))
                {
                    if (statsDisplayMode_ != StatsDisplayMode::FpsAndMs)
                    {
                        statsDisplayMode_ = StatsDisplayMode::FpsAndMs;
                        MarkProjectDirty();
                    }
                }
                ImGui::EndPopup();
            }
            ImGui::SameLine();
            ImGui::TextDisabled("%s", StatsDisplayModeLabel(statsDisplayMode_));
            ImGui::SameLine();
            if (ImGui::Button("Launcher", ImVec2(78.0f, 0.0f)))
            {
                requestLauncher = true;
            }
            ImGui::Separator();

            const ImVec2 canvasPos = ImGui::GetCursorScreenPos();
            ImVec2 canvasSize = ImGui::GetContentRegionAvail();
            canvasSize.x = std::max(canvasSize.x, 16.0f);
            canvasSize.y = std::max(canvasSize.y, 16.0f);

            renderer_.RenderScene(
                sceneNodes_,
                selectedSceneNodes_,
                camera_,
                physics_,
                currentProject_.ContentPath(),
                viewportMode_,
                showEditorOverlays_,
                gizmoMode_,
                PrimarySelectedSceneNodeIndex(),
                GizmoAxis::None,
                canvasPos,
                canvasSize);

            ImDrawList* drawList = ImGui::GetWindowDrawList();
            const ImVec2 canvasMax(canvasPos.x + canvasSize.x, canvasPos.y + canvasSize.y);
            const ImU32 accent = IM_COL32(82, 192, 230, 255);
            const ImU32 subtle = IM_COL32(144, 159, 170, 255);
            const ImU32 panelBg = IM_COL32(8, 11, 16, 255);

            if (renderer_.SceneTextureId() != 0)
            {
                ImGui::Image(renderer_.SceneTextureId(), canvasSize);
            }
            else
            {
                ImGui::InvisibleButton("##ViewportCanvas", canvasSize);
                drawList->AddRectFilled(canvasPos, canvasMax, panelBg);
            }

            const bool viewportHovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
            if (showEditorOverlays_)
            {
                DrawSelectedStaticMeshScreenOutlines(drawList, canvasPos, canvasSize);
            }

            if (ImGui::BeginDragDropTarget())
            {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("NEO_MESH_ASSET"))
                {
                    const char* droppedPath = static_cast<const char*>(payload->Data);
                    if (droppedPath != nullptr && payload->DataSize > 1)
                    {
                        AddStaticMeshNode(std::string(droppedPath, static_cast<std::size_t>(payload->DataSize) - 1));
                    }
                }
                ImGui::EndDragDropTarget();
            }

            UpdateViewportGizmoHotkeys(viewportHovered);

            const bool selectionModifierDown = IsCtrlModifierDown() || IsShiftModifierDown();
            const bool gizmoUsing = selectionModifierDown ? false : DrawViewportImGuizmo(canvasPos, canvasSize);
            const bool gizmoHovered = showEditorOverlays_ && !selectionModifierDown && ImGuizmo::IsOver();
            HandleViewportSelection(canvasPos, canvasSize, viewportHovered, gizmoUsing || gizmoHovered);
            UpdateViewportCamera(deltaSeconds, viewportHovered && !gizmoUsing && !gizmoHovered);

            const ImVec2 controlsSize(258.0f, 76.0f);
            const ImVec2 controlsPos(
                std::max(canvasPos.x + 16.0f, canvasMax.x - controlsSize.x - 16.0f),
                canvasPos.y + 16.0f);
            if (showEditorOverlays_)
            {
                drawList->AddRectFilled(
                    controlsPos,
                    ImVec2(controlsPos.x + controlsSize.x, controlsPos.y + controlsSize.y),
                    IM_COL32(7, 10, 14, 210),
                    10.0f);
                drawList->AddRect(
                    controlsPos,
                    ImVec2(controlsPos.x + controlsSize.x, controlsPos.y + controlsSize.y),
                    IM_COL32(78, 96, 114, 180),
                    10.0f,
                    0,
                    1.0f);
                drawList->AddText(ImVec2(controlsPos.x + 12.0f, controlsPos.y + 10.0f), accent, "Viewport Controls");
                drawList->AddText(ImVec2(controlsPos.x + 12.0f, controlsPos.y + 30.0f), subtle, "RMB look | RMB + WASD fly");
                drawList->AddText(ImVec2(controlsPos.x + 12.0f, controlsPos.y + 48.0f), subtle, "Shift fast | Alt slow");
                drawList->AddText(ImVec2(controlsPos.x + 12.0f, controlsPos.y + 64.0f), subtle, "W/R/S tool | Ctrl toggle | Shift add");

                const std::string footerText = std::string(SimulationStatusLabel()) + " | " + GizmoModeLabel(gizmoMode_);
                drawList->AddText(ImVec2(canvasPos.x + 16.0f, canvasMax.y - 24.0f), subtle, footerText.c_str());
            }

            std::string statsText;
            switch (statsDisplayMode_)
            {
            case StatsDisplayMode::Fps:
            {
                char buffer[64];
                std::snprintf(buffer, sizeof(buffer), "FPS %.0f", smoothedFrameFps_);
                statsText = buffer;
                break;
            }
            case StatsDisplayMode::Ms:
            {
                char buffer[64];
                std::snprintf(buffer, sizeof(buffer), "%.2f ms", smoothedFrameMs_);
                statsText = buffer;
                break;
            }
            case StatsDisplayMode::FpsAndMs:
            {
                char buffer[96];
                std::snprintf(buffer, sizeof(buffer), "FPS %.0f | %.2f ms", smoothedFrameFps_, smoothedFrameMs_);
                statsText = buffer;
                break;
            }
            }

            if (showEditorOverlays_ && !statsText.empty())
            {
                const ImVec2 statsTextSize = ImGui::CalcTextSize(statsText.c_str());
                const ImVec2 statsBadgeSize(statsTextSize.x + 24.0f, statsTextSize.y + 12.0f);
                const ImVec2 statsBadgePos(
                    std::max(canvasPos.x + 16.0f, canvasPos.x + canvasSize.x - statsBadgeSize.x - 16.0f),
                    controlsPos.y + controlsSize.y + 12.0f);
                drawList->AddRectFilled(
                    statsBadgePos,
                    ImVec2(statsBadgePos.x + statsBadgeSize.x, statsBadgePos.y + statsBadgeSize.y),
                    IM_COL32(7, 10, 14, 220),
                    8.0f);
                drawList->AddRect(
                    statsBadgePos,
                    ImVec2(statsBadgePos.x + statsBadgeSize.x, statsBadgePos.y + statsBadgeSize.y),
                    IM_COL32(78, 96, 114, 180),
                    8.0f,
                    0,
                    1.0f);
                drawList->AddText(ImVec2(statsBadgePos.x + 12.0f, statsBadgePos.y + 6.0f), accent, statsText.c_str());
            }
            ImGui::End();
            if (requestLauncher)
            {
                ReturnToLauncher();
            }
        }

        void DrawOutlinerWindow()
        {
            ImGui::Begin("Outliner");
            ImGui::TextDisabled("Scene Hierarchy");
            ImGui::SameLine();
            ImGui::TextDisabled("| %zu selected", SelectedSceneNodeCount());
            ImGui::SameLine();
            if (ImGui::Button("+", ImVec2(24.0f, 0.0f)))
            {
                ImGui::OpenPopup("##AddSceneNodePopup");
            }
            if (ImGui::BeginPopup("##AddSceneNodePopup"))
            {
                ImGui::TextDisabled("Add Supported Object");
                ImGui::Separator();
                if (ImGui::Selectable("Camera"))
                {
                    AddSceneNode(SceneNodeKind::SceneCamera);
                }
                if (ImGui::Selectable("Cube"))
                {
                    AddSceneNode(SceneNodeKind::StaticBox);
                }
                if (ImGui::Selectable("Directional Light"))
                {
                    AddSceneNode(SceneNodeKind::DirectionalLight);
                }
                if (ImGui::Selectable("Point Light"))
                {
                    AddSceneNode(SceneNodeKind::PointLight);
                }
                if (ImGui::Selectable("Sky Atmosphere"))
                {
                    AddSceneNode(SceneNodeKind::SkyAtmosphere);
                }
                if (ImGui::Selectable("Sky Light"))
                {
                    AddSceneNode(SceneNodeKind::SkyLight);
                }
                if (ImGui::Selectable("Post Process Volume"))
                {
                    AddSceneNode(SceneNodeKind::PostProcessVolume);
                }
                ImGui::EndPopup();
            }
            ImGui::Separator();

            if (ImGui::BeginChild("##OutlinerList", ImVec2(0.0f, 0.0f), false))
            {
                for (size_t i = 0; i < sceneNodes_.size(); ++i)
                {
                    if (!IsUserFacingSceneNodeIndex(static_cast<int>(i)))
                    {
                        continue;
                    }

                    ImGui::PushID(static_cast<int>(i));
                    const int nodeIndex = static_cast<int>(i);
                    const bool selected = IsSceneNodeSelected(nodeIndex);
                    if (ImGui::Selectable(sceneNodes_[i].name.c_str(), selected, ImGuiSelectableFlags_AllowDoubleClick))
                    {
                        ApplySceneSelectionClick(nodeIndex, IsCtrlModifierDown(), IsShiftModifierDown());
                    }
                    if (selected && PrimarySelectedSceneNodeIndex() == nodeIndex)
                    {
                        ImGui::SetItemDefaultFocus();
                    }
                    ImGui::PopID();
                }

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::TextDisabled("Details");
                const SceneNodeState* node = PrimarySelectedSceneNode();
                if (node == nullptr)
                {
                    ImGui::TextDisabled("Nothing selected.");
                    ImGui::TextWrapped("Select from the viewport or the outliner.");
                }
                else
                {
                    ImGui::Text("Primary: %s", node->name.c_str());
                    ImGui::Text("Kind: %s", SceneNodeKindLabel(node->kind));
                    ImGui::Text("Session: %s", SimulationStatusLabel());
                    ImGui::Text("Tool: %s", GizmoModeLabel(gizmoMode_));
                    if (SelectedSceneNodeCount() > 1)
                    {
                        ImGui::TextDisabled("Editing uses the primary selection.");
                    }
                    if (node->kind == SceneNodeKind::EditorCamera || node->kind == SceneNodeKind::SceneCamera)
                    {
                        ImGui::Text("Camera is controlled directly in the viewport.");
                    }
                    else if (node->kind == SceneNodeKind::PhysicsFloor)
                    {
                        ImGui::Text("Static collider preview.");
                    }
                    else if (node->kind == SceneNodeKind::DynamicBox || node->kind == SceneNodeKind::StaticBox)
                    {
                        ImGui::Text("Mobility: %s", NodeMobilityLabel(node->mobility));
                        ImGui::Text("Physics: %s", node->physics.simulate ? "Simulated" : "Off");
                    }
                    else if (node->kind == SceneNodeKind::StaticMesh)
                    {
                        ImGui::Text("Imported mesh instance.");
                        ImGui::Text("Mobility: %s", NodeMobilityLabel(node->mobility));
                        ImGui::Text("Physics: %s", node->physics.simulate ? "Simulated" : "Off");
                    }
                    else if (node->kind == SceneNodeKind::DirectionalLight)
                    {
                        ImGui::Text("Directional light.");
                    }
                    else if (node->kind == SceneNodeKind::PointLight)
                    {
                        ImGui::Text("Point light.");
                    }
                    else if (node->kind == SceneNodeKind::SkyAtmosphere)
                    {
                        ImGui::Text("Optional sky atmosphere.");
                    }
                    else if (node->kind == SceneNodeKind::SkyLight)
                    {
                        ImGui::Text("Ambient sky light.");
                    }
                }
            }
            ImGui::EndChild();
            ImGui::End();
        }

        void UpdateViewportCamera(float deltaSeconds, bool viewportHovered)
        {
            const bool windowFocused = GetForegroundWindow() == hwnd_;
            const bool rightMouseDown = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;

            if (!viewportCameraActive_)
            {
                if (!windowFocused || !viewportHovered || !rightMouseDown)
                {
                    return;
                }

                viewportCameraActive_ = true;
                SetCapture(hwnd_);
                GetCursorPos(&viewportCameraAnchorScreen_);
            }

            if (!windowFocused || !rightMouseDown)
            {
                viewportCameraActive_ = false;
                if (GetCapture() == hwnd_)
                {
                    ReleaseCapture();
                }
                return;
            }

            POINT currentCursorScreen{};
            GetCursorPos(&currentCursorScreen);

            const float mouseDeltaX = static_cast<float>(currentCursorScreen.x - viewportCameraAnchorScreen_.x);
            const float mouseDeltaY = static_cast<float>(currentCursorScreen.y - viewportCameraAnchorScreen_.y);

            if (std::fabs(mouseDeltaX) > 0.0f || std::fabs(mouseDeltaY) > 0.0f)
            {
                camera_.yawDegrees += mouseDeltaX * camera_.lookSensitivity;
                camera_.pitchDegrees = std::clamp(camera_.pitchDegrees - mouseDeltaY * camera_.lookSensitivity, -89.0f, 89.0f);
                SetCursorPos(viewportCameraAnchorScreen_.x, viewportCameraAnchorScreen_.y);
            }

            const bool fastMove = (GetAsyncKeyState(VK_LSHIFT) & 0x8000) != 0 || (GetAsyncKeyState(VK_RSHIFT) & 0x8000) != 0;
            const bool slowMove = (GetAsyncKeyState(VK_LMENU) & 0x8000) != 0 || (GetAsyncKeyState(VK_RMENU) & 0x8000) != 0;

            float movementSpeed = camera_.moveSpeed;
            if (fastMove)
            {
                movementSpeed *= 3.0f;
            }
            else if (slowMove)
            {
                movementSpeed *= 0.35f;
            }

            const Vec3f forward = GetCameraForward(camera_.yawDegrees, camera_.pitchDegrees);
            const Vec3f worldUp{ 0.0f, 1.0f, 0.0f };
            Vec3f right = Cross(worldUp, Vec3f{ forward.x, 0.0f, forward.z });
            if (LengthSquared(right) <= 0.000001f)
            {
                constexpr float kPi = 3.14159265358979323846f;
                const float yawRadians = camera_.yawDegrees * kPi / 180.0f;
                right = Vec3f{ std::cos(yawRadians), 0.0f, -std::sin(yawRadians) };
            }
            right = Normalize(right);
            const Vec3f up = worldUp;

            Vec3f movement{};
            if ((GetAsyncKeyState('W') & 0x8000) != 0)
            {
                movement += forward;
            }
            if ((GetAsyncKeyState('S') & 0x8000) != 0)
            {
                movement -= forward;
            }
            if ((GetAsyncKeyState('D') & 0x8000) != 0)
            {
                movement += right;
            }
            if ((GetAsyncKeyState('A') & 0x8000) != 0)
            {
                movement -= right;
            }
            if ((GetAsyncKeyState('E') & 0x8000) != 0)
            {
                movement += up;
            }
            if ((GetAsyncKeyState('Q') & 0x8000) != 0)
            {
                movement -= up;
            }

            if (LengthSquared(movement) > 0.0001f)
            {
                movement = Normalize(movement);
                movement = movement * (movementSpeed * deltaSeconds);
                camera_.position[0] += movement.x;
                camera_.position[1] += movement.y;
                camera_.position[2] += movement.z;
            }

            SyncCameraNodeFromCameraState();
            ImGui::SetMouseCursor(ImGuiMouseCursor_None);
        }

        static const char* MeshCollisionModeLabel(MeshCollisionMode mode)
        {
            switch (mode)
            {
            case MeshCollisionMode::None:
                return "No Collision";
            case MeshCollisionMode::SimpleBox:
                return "Simple Box";
            case MeshCollisionMode::CustomBox:
                return "Custom Box";
            case MeshCollisionMode::ComplexMesh:
                return "Complex Mesh";
            case MeshCollisionMode::CustomSphere:
                return "Custom Sphere";
            case MeshCollisionMode::CustomCapsule:
                return "Custom Capsule";
            default:
                return "Simple Box";
            }
        }

        static std::string MeshAssetSettingsKey(const std::string& relativePath)
        {
            return ToLowerAsciiCopy(std::filesystem::path(relativePath).lexically_normal().generic_string());
        }

        std::filesystem::path MeshAssetSettingsPath(const std::string& relativePath) const
        {
            if (!currentProject_.IsValid() || relativePath.empty())
            {
                return {};
            }

            return (currentProject_.ContentPath() / std::filesystem::path(relativePath + ".meta")).lexically_normal();
        }

        std::filesystem::path LegacyMeshAssetSettingsPath(const std::string& relativePath) const
        {
            if (!currentProject_.IsValid() || relativePath.empty())
            {
                return {};
            }

            return (currentProject_.ContentPath() / std::filesystem::path(relativePath + ".neo-mesh")).lexically_normal();
        }

        MeshCollisionSettings LoadMeshCollisionSettings(const std::string& relativePath) const
        {
            MeshCollisionSettings settings{};
            std::filesystem::path settingsPath = MeshAssetSettingsPath(relativePath);
            if (settingsPath.empty())
            {
                return settings;
            }

            std::error_code ec;
            if (!std::filesystem::exists(settingsPath, ec))
            {
                const std::filesystem::path legacySettingsPath = LegacyMeshAssetSettingsPath(relativePath);
                if (!legacySettingsPath.empty() && std::filesystem::exists(legacySettingsPath, ec))
                {
                    settingsPath = legacySettingsPath;
                }
            }

            std::ifstream file(settingsPath);
            if (!file)
            {
                return settings;
            }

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
                try
                {
                    if (key == "collisionMode")
                    {
                        settings.mode = static_cast<MeshCollisionMode>(std::clamp(std::stoi(value), 0, 5));
                    }
                    else if (key == "customBoxCenter")
                    {
                        std::sscanf(value.c_str(), "%f,%f,%f",
                            &settings.customBoxCenter[0],
                            &settings.customBoxCenter[1],
                            &settings.customBoxCenter[2]);
                    }
                    else if (key == "customShapeRotation")
                    {
                        std::sscanf(value.c_str(), "%f,%f,%f",
                            &settings.customShapeRotation[0],
                            &settings.customShapeRotation[1],
                            &settings.customShapeRotation[2]);
                    }
                    else if (key == "customBoxHalfExtent")
                    {
                        std::sscanf(value.c_str(), "%f,%f,%f",
                            &settings.customBoxHalfExtent[0],
                            &settings.customBoxHalfExtent[1],
                            &settings.customBoxHalfExtent[2]);
                    }
                    else if (key == "customSphereRadius")
                    {
                        settings.customSphereRadius = std::stof(value);
                    }
                    else if (key == "customCapsuleRadius")
                    {
                        settings.customCapsuleRadius = std::stof(value);
                    }
                    else if (key == "customCapsuleHalfHeight")
                    {
                        settings.customCapsuleHalfHeight = std::stof(value);
                    }
                    else if (key == "defaultScale")
                    {
                        std::sscanf(value.c_str(), "%f,%f,%f",
                            &settings.defaultScale[0],
                            &settings.defaultScale[1],
                            &settings.defaultScale[2]);
                    }
                    else if (key == "defaultShader")
                    {
                        settings.defaultShaderPath = value;
                    }
                }
                catch (...)
                {
                }
            }

            for (float& extent : settings.customBoxHalfExtent)
            {
                extent = std::max(0.025f, extent);
            }
            settings.customSphereRadius = std::max(0.025f, settings.customSphereRadius);
            settings.customCapsuleRadius = std::max(0.025f, settings.customCapsuleRadius);
            settings.customCapsuleHalfHeight = std::max(0.0f, settings.customCapsuleHalfHeight);
            for (float& scale : settings.defaultScale)
            {
                scale = std::max(0.05f, scale);
            }
            return settings;
        }

        void SaveMeshCollisionSettings(const std::string& relativePath, const MeshCollisionSettings& settings)
        {
            const std::filesystem::path settingsPath = MeshAssetSettingsPath(relativePath);
            if (settingsPath.empty())
            {
                return;
            }

            std::error_code ec;
            std::filesystem::create_directories(settingsPath.parent_path(), ec);
            std::ofstream file(settingsPath, std::ios::trunc);
            if (!file)
            {
                return;
            }

            file << "collisionMode=" << static_cast<int>(settings.mode) << '\n';
            file << "customBoxCenter="
                << settings.customBoxCenter[0] << ','
                << settings.customBoxCenter[1] << ','
                << settings.customBoxCenter[2] << '\n';
            file << "customShapeRotation="
                << settings.customShapeRotation[0] << ','
                << settings.customShapeRotation[1] << ','
                << settings.customShapeRotation[2] << '\n';
            file << "customBoxHalfExtent="
                << settings.customBoxHalfExtent[0] << ','
                << settings.customBoxHalfExtent[1] << ','
                << settings.customBoxHalfExtent[2] << '\n';
            file << "customSphereRadius=" << settings.customSphereRadius << '\n';
            file << "customCapsuleRadius=" << settings.customCapsuleRadius << '\n';
            file << "customCapsuleHalfHeight=" << settings.customCapsuleHalfHeight << '\n';
            file << "defaultScale="
                << settings.defaultScale[0] << ','
                << settings.defaultScale[1] << ','
                << settings.defaultScale[2] << '\n';
            file << "defaultShader=" << settings.defaultShaderPath << '\n';
        }

        MeshCollisionSettings& MeshCollisionSettingsForAsset(const std::string& relativePath)
        {
            const std::string key = MeshAssetSettingsKey(relativePath);
            const auto it = meshCollisionSettings_.find(key);
            if (it != meshCollisionSettings_.end())
            {
                return it->second;
            }

            MeshCollisionSettings settings = LoadMeshCollisionSettings(relativePath);
            return meshCollisionSettings_.emplace(key, settings).first->second;
        }

        void EnsureMeshCollisionSettingsLoadedForScene()
        {
            for (const SceneNodeState& node : sceneNodes_)
            {
                if (node.kind == SceneNodeKind::StaticMesh && !node.assetPath.empty())
                {
                    (void)MeshCollisionSettingsForAsset(node.assetPath);
                }
            }
        }

        void OpenStaticMeshEditor(const std::string& relativePath)
        {
            if (relativePath.empty())
            {
                return;
            }

            staticMeshEditorAssetPath_ = relativePath;
            staticMeshEditorOpen_ = true;
            (void)MeshCollisionSettingsForAsset(relativePath);
            FrameStaticMeshEditorCameraToBounds(StaticMeshPreviewForAsset(relativePath).bounds);
        }

        void RebuildPhysicsBodiesIfPlaying()
        {
            if (viewportMode_ == ViewportMode::Play)
            {
                EnsureMeshCollisionSettingsLoadedForScene();
                physics_.RebuildSceneBodies(sceneNodes_, currentProject_.ContentPath(), meshCollisionSettings_);
            }
        }

        struct StaticMeshPreviewData
        {
            struct Triangle
            {
                Vec3f p0{};
                Vec3f p1{};
                Vec3f p2{};
                Vec3f n0{};
                Vec3f n1{};
                Vec3f n2{};
            };

            bool loaded = false;
            Bounds3f bounds{};
            std::vector<std::pair<Vec3f, Vec3f>> edges{};
            std::vector<Triangle> triangles{};
            std::string error{};
        };

        const StaticMeshPreviewData& StaticMeshPreviewForAsset(const std::string& relativePath)
        {
            const std::string key = MeshAssetSettingsKey(relativePath);
            const auto existing = staticMeshPreviewCache_.find(key);
            if (existing != staticMeshPreviewCache_.end())
            {
                return existing->second;
            }

            StaticMeshPreviewData preview{};
            const std::filesystem::path meshPath = ResolveRuntimeMeshPath(currentProject_.ContentPath(), relativePath);
            Neo::Assets::ImportedModel importedModel;
            std::string errorMessage;
            if (!Neo::Assets::LoadModel(meshPath, importedModel, errorMessage))
            {
                preview.error = errorMessage.empty() ? "Failed to load mesh preview." : errorMessage;
                return staticMeshPreviewCache_.emplace(key, std::move(preview)).first->second;
            }

            constexpr std::size_t kMaxPreviewEdges = 12000;
            constexpr std::size_t kMaxPreviewTriangles = 6000;
            for (const Neo::Assets::ImportedSubmesh& submesh : importedModel.submeshes)
            {
                if (submesh.vertices.empty() || submesh.indices.size() < 3)
                {
                    continue;
                }

                std::vector<Vec3f> positions;
                positions.reserve(submesh.vertices.size());
                std::vector<Vec3f> normals;
                normals.reserve(submesh.vertices.size());
                for (const Neo::Assets::ImportedVertex& vertex : submesh.vertices)
                {
                    Vec3f position{ vertex.position[0], vertex.position[1], vertex.position[2] };
                    positions.push_back(position);
                    normals.push_back(Normalize(Vec3f{ vertex.normal[0], vertex.normal[1], vertex.normal[2] }));
                    ExpandBounds(preview.bounds, position);
                }

                const std::size_t triangleCount = submesh.indices.size() / 3;
                struct PositionKey
                {
                    int x = 0;
                    int y = 0;
                    int z = 0;

                    bool operator==(const PositionKey& other) const
                    {
                        return x == other.x && y == other.y && z == other.z;
                    }
                };

                struct PositionKeyHash
                {
                    std::size_t operator()(const PositionKey& key) const
                    {
                        std::size_t hash = 1469598103934665603ull;
                        auto mix = [&](int value)
                            {
                                hash ^= static_cast<std::size_t>(value);
                                hash *= 1099511628211ull;
                            };
                        mix(key.x);
                        mix(key.y);
                        mix(key.z);
                        return hash;
                    }
                };

                auto makePositionKey = [](const Vec3f& position) -> PositionKey
                    {
                        constexpr float kPositionWeldScale = 10000.0f;
                        return PositionKey{
                            static_cast<int>(std::lround(position.x * kPositionWeldScale)),
                            static_cast<int>(std::lround(position.y * kPositionWeldScale)),
                            static_cast<int>(std::lround(position.z * kPositionWeldScale)) };
                    };

                std::unordered_map<PositionKey, Vec3f, PositionKeyHash> weldedNormalSums;
                weldedNormalSums.reserve(positions.size());
                for (std::size_t triangle = 0; triangle + 2 < submesh.indices.size(); triangle += 3)
                {
                    const std::uint32_t i0 = submesh.indices[triangle + 0];
                    const std::uint32_t i1 = submesh.indices[triangle + 1];
                    const std::uint32_t i2 = submesh.indices[triangle + 2];
                    if (i0 >= positions.size() || i1 >= positions.size() || i2 >= positions.size())
                    {
                        continue;
                    }

                    const Vec3f edge01 = positions[i1] - positions[i0];
                    const Vec3f edge02 = positions[i2] - positions[i0];
                    const Vec3f faceNormal = Normalize(Cross(edge01, edge02));
                    if (LengthSquared(faceNormal) <= 0.000001f)
                    {
                        continue;
                    }

                    weldedNormalSums[makePositionKey(positions[i0])] += faceNormal;
                    weldedNormalSums[makePositionKey(positions[i1])] += faceNormal;
                    weldedNormalSums[makePositionKey(positions[i2])] += faceNormal;
                }

                std::vector<Vec3f> smoothNormals;
                smoothNormals.reserve(positions.size());
                for (std::size_t vertexIndex = 0; vertexIndex < positions.size(); ++vertexIndex)
                {
                    Vec3f normal = normals[vertexIndex];
                    const auto normalIt = weldedNormalSums.find(makePositionKey(positions[vertexIndex]));
                    if (normalIt != weldedNormalSums.end())
                    {
                        const Vec3f weldedNormal = Normalize(normalIt->second);
                        if (LengthSquared(weldedNormal) > 0.000001f)
                        {
                            normal = weldedNormal;
                        }
                    }
                    smoothNormals.push_back(normal);
                }

                const std::size_t triangleStride = std::max<std::size_t>(1, triangleCount / std::max<std::size_t>(1, kMaxPreviewTriangles));
                for (std::size_t triangle = 0; triangle + 2 < submesh.indices.size(); triangle += 3 * triangleStride)
                {
                    const std::uint32_t i0 = submesh.indices[triangle + 0];
                    const std::uint32_t i1 = submesh.indices[triangle + 1];
                    const std::uint32_t i2 = submesh.indices[triangle + 2];
                    if (i0 >= positions.size() || i1 >= positions.size() || i2 >= positions.size())
                    {
                        continue;
                    }

                    if (preview.triangles.size() < kMaxPreviewTriangles)
                    {
                        const Vec3f edge01 = positions[i1] - positions[i0];
                        const Vec3f edge02 = positions[i2] - positions[i0];
                        const Vec3f faceNormal = Normalize(Cross(edge01, edge02));
                        Vec3f n0 = LengthSquared(smoothNormals[i0]) > 0.000001f ? smoothNormals[i0] : faceNormal;
                        Vec3f n1 = LengthSquared(smoothNormals[i1]) > 0.000001f ? smoothNormals[i1] : faceNormal;
                        Vec3f n2 = LengthSquared(smoothNormals[i2]) > 0.000001f ? smoothNormals[i2] : faceNormal;
                        preview.triangles.push_back(StaticMeshPreviewData::Triangle{
                            positions[i0],
                            positions[i1],
                            positions[i2],
                            n0,
                            n1,
                            n2 });
                    }

                    if (preview.edges.size() < kMaxPreviewEdges)
                    {
                        preview.edges.emplace_back(positions[i0], positions[i1]);
                        preview.edges.emplace_back(positions[i1], positions[i2]);
                        preview.edges.emplace_back(positions[i2], positions[i0]);
                    }
                }
            }

            preview.loaded = preview.bounds.valid;
            return staticMeshPreviewCache_.emplace(key, std::move(preview)).first->second;
        }

        static bool IsCustomCollisionMode(MeshCollisionMode mode)
        {
            return mode == MeshCollisionMode::CustomBox
                || mode == MeshCollisionMode::CustomSphere
                || mode == MeshCollisionMode::CustomCapsule;
        }

        static TransformState CustomCollisionTransform(const MeshCollisionSettings& settings)
        {
            TransformState transform{};
            transform.position = settings.customBoxCenter;
            transform.rotation = settings.customShapeRotation;

            if (settings.mode == MeshCollisionMode::CustomSphere)
            {
                const float diameter = std::max(0.025f, settings.customSphereRadius) * 2.0f;
                transform.scale = { diameter, diameter, diameter };
            }
            else if (settings.mode == MeshCollisionMode::CustomCapsule)
            {
                const float diameter = std::max(0.025f, settings.customCapsuleRadius) * 2.0f;
                const float height = (std::max(0.0f, settings.customCapsuleHalfHeight) + std::max(0.025f, settings.customCapsuleRadius)) * 2.0f;
                transform.scale = { diameter, height, diameter };
            }
            else
            {
                transform.scale =
                {
                    std::max(0.025f, settings.customBoxHalfExtent[0]) * 2.0f,
                    std::max(0.025f, settings.customBoxHalfExtent[1]) * 2.0f,
                    std::max(0.025f, settings.customBoxHalfExtent[2]) * 2.0f
                };
            }

            return transform;
        }

        static void ApplyCustomCollisionTransform(MeshCollisionSettings& settings, const TransformState& transform)
        {
            settings.customBoxCenter = transform.position;
            settings.customShapeRotation =
            {
                NormalizeDegrees(transform.rotation[0]),
                NormalizeDegrees(transform.rotation[1]),
                NormalizeDegrees(transform.rotation[2])
            };

            if (settings.mode == MeshCollisionMode::CustomSphere)
            {
                settings.customSphereRadius = std::max({
                    std::abs(transform.scale[0]),
                    std::abs(transform.scale[1]),
                    std::abs(transform.scale[2]) }) * 0.5f;
            }
            else if (settings.mode == MeshCollisionMode::CustomCapsule)
            {
                settings.customCapsuleRadius = std::max(std::abs(transform.scale[0]), std::abs(transform.scale[2])) * 0.5f;
                settings.customCapsuleHalfHeight = std::max(0.0f, std::abs(transform.scale[1]) * 0.5f - settings.customCapsuleRadius);
            }
            else
            {
                settings.customBoxHalfExtent =
                {
                    std::max(0.025f, std::abs(transform.scale[0]) * 0.5f),
                    std::max(0.025f, std::abs(transform.scale[1]) * 0.5f),
                    std::max(0.025f, std::abs(transform.scale[2]) * 0.5f)
                };
            }
        }

        static const char* StaticMeshPreviewModeLabel(StaticMeshPreviewMode mode)
        {
            return mode == StaticMeshPreviewMode::Solid ? "Solid" : "Wireframe";
        }

        void FrameStaticMeshEditorCameraToBounds(const Bounds3f& bounds)
        {
            Vec3f center{};
            float radius = 1.5f;
            if (bounds.valid)
            {
                center =
                {
                    (bounds.min.x + bounds.max.x) * 0.5f,
                    (bounds.min.y + bounds.max.y) * 0.5f,
                    (bounds.min.z + bounds.max.z) * 0.5f
                };
                const Vec3f extent = bounds.max - bounds.min;
                radius = std::max(0.75f, std::sqrt(LengthSquared(extent)) * 0.5f);
            }

            staticMeshEditorCamera_.position = { center.x, center.y + radius * 0.18f, center.z - radius * 2.85f };
            staticMeshEditorCamera_.yawDegrees = 0.0f;
            staticMeshEditorCamera_.pitchDegrees = 0.0f;
        }

        void UpdateStaticMeshPreviewCamera(float deltaSeconds, bool previewHovered)
        {
            const bool windowFocused = GetForegroundWindow() == hwnd_;
            const bool rightMouseDown = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;

            if (!staticMeshPreviewCameraActive_)
            {
                if (!windowFocused || !previewHovered || !rightMouseDown || viewportCameraActive_)
                {
                    return;
                }

                staticMeshPreviewCameraActive_ = true;
                SetCapture(hwnd_);
                GetCursorPos(&staticMeshPreviewCameraAnchorScreen_);
            }

            if (!windowFocused || !rightMouseDown)
            {
                staticMeshPreviewCameraActive_ = false;
                if (GetCapture() == hwnd_)
                {
                    ReleaseCapture();
                }
                return;
            }

            POINT currentCursorScreen{};
            GetCursorPos(&currentCursorScreen);

            const float mouseDeltaX = static_cast<float>(currentCursorScreen.x - staticMeshPreviewCameraAnchorScreen_.x);
            const float mouseDeltaY = static_cast<float>(currentCursorScreen.y - staticMeshPreviewCameraAnchorScreen_.y);
            if (std::fabs(mouseDeltaX) > 0.0f || std::fabs(mouseDeltaY) > 0.0f)
            {
                staticMeshEditorCamera_.yawDegrees += mouseDeltaX * staticMeshEditorCamera_.lookSensitivity;
                staticMeshEditorCamera_.pitchDegrees = std::clamp(staticMeshEditorCamera_.pitchDegrees - mouseDeltaY * staticMeshEditorCamera_.lookSensitivity, -89.0f, 89.0f);
                SetCursorPos(staticMeshPreviewCameraAnchorScreen_.x, staticMeshPreviewCameraAnchorScreen_.y);
            }

            const bool fastMove = (GetAsyncKeyState(VK_LSHIFT) & 0x8000) != 0 || (GetAsyncKeyState(VK_RSHIFT) & 0x8000) != 0;
            const bool slowMove = (GetAsyncKeyState(VK_LMENU) & 0x8000) != 0 || (GetAsyncKeyState(VK_RMENU) & 0x8000) != 0;
            float movementSpeed = staticMeshEditorCamera_.moveSpeed;
            if (fastMove)
            {
                movementSpeed *= 3.0f;
            }
            else if (slowMove)
            {
                movementSpeed *= 0.35f;
            }

            const Vec3f forward = GetCameraForward(staticMeshEditorCamera_.yawDegrees, staticMeshEditorCamera_.pitchDegrees);
            const Vec3f worldUp{ 0.0f, 1.0f, 0.0f };
            Vec3f right = Cross(worldUp, Vec3f{ forward.x, 0.0f, forward.z });
            if (LengthSquared(right) <= 0.000001f)
            {
                constexpr float kPi = 3.14159265358979323846f;
                const float yawRadians = staticMeshEditorCamera_.yawDegrees * kPi / 180.0f;
                right = Vec3f{ std::cos(yawRadians), 0.0f, -std::sin(yawRadians) };
            }
            right = Normalize(right);

            Vec3f movement{};
            if ((GetAsyncKeyState('W') & 0x8000) != 0) { movement += forward; }
            if ((GetAsyncKeyState('S') & 0x8000) != 0) { movement -= forward; }
            if ((GetAsyncKeyState('D') & 0x8000) != 0) { movement += right; }
            if ((GetAsyncKeyState('A') & 0x8000) != 0) { movement -= right; }
            if ((GetAsyncKeyState('E') & 0x8000) != 0) { movement += worldUp; }
            if ((GetAsyncKeyState('Q') & 0x8000) != 0) { movement -= worldUp; }

            if (LengthSquared(movement) > 0.0001f)
            {
                movement = Normalize(movement) * (movementSpeed * deltaSeconds);
                staticMeshEditorCamera_.position[0] += movement.x;
                staticMeshEditorCamera_.position[1] += movement.y;
                staticMeshEditorCamera_.position[2] += movement.z;
            }

            ImGui::SetMouseCursor(ImGuiMouseCursor_None);
        }

        void DrawStaticMeshPreviewPane(const std::string& relativePath, const StaticMeshAssetStats& stats, bool statsReady, float deltaSeconds)
        {
            ImGui::TextDisabled("Preview");
            ImGui::SameLine();
            if (ImGui::SmallButton(StaticMeshPreviewModeLabel(staticMeshPreviewMode_)))
            {
                staticMeshPreviewMode_ = staticMeshPreviewMode_ == StaticMeshPreviewMode::Solid
                    ? StaticMeshPreviewMode::Wireframe
                    : StaticMeshPreviewMode::Solid;
                MarkProjectDirty();
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Frame"))
            {
                const StaticMeshPreviewData& framePreview = StaticMeshPreviewForAsset(relativePath);
                FrameStaticMeshEditorCameraToBounds(framePreview.bounds);
            }
            ImGui::Separator();

            ImVec2 previewSize = ImGui::GetContentRegionAvail();
            previewSize.y = std::max(260.0f, previewSize.y - 4.0f);
            const ImVec2 previewPos = ImGui::GetCursorScreenPos();
            ImGui::Dummy(previewSize);
            const ImVec2 previewMax(previewPos.x + previewSize.x, previewPos.y + previewSize.y);
            const bool previewHovered = ImGui::IsMouseHoveringRect(previewPos, previewMax, true);
            UpdateStaticMeshEditorGizmoHotkeys(previewHovered);
            UpdateStaticMeshPreviewCamera(deltaSeconds, previewHovered && (!showEditorOverlays_ || (!ImGuizmo::IsUsing() && !ImGuizmo::IsOver())));

            ImDrawList* drawList = ImGui::GetWindowDrawList();
            drawList->AddRectFilled(previewPos, previewMax, IM_COL32(7, 10, 14, 255), 6.0f);
            drawList->AddRect(previewPos, previewMax, IM_COL32(58, 76, 94, 255), 6.0f);

            const StaticMeshPreviewData& preview = StaticMeshPreviewForAsset(relativePath);
            if (!preview.loaded || !preview.bounds.valid)
            {
                const char* message = preview.error.empty() ? "No preview geometry loaded." : preview.error.c_str();
                drawList->AddText(ImVec2(previewPos.x + 16.0f, previewPos.y + 16.0f), IM_COL32(180, 192, 202, 255), message);
                return;
            }

            MeshCollisionSettings& collisionSettings = MeshCollisionSettingsForAsset(relativePath);
            const Vec3f cameraPosition{ staticMeshEditorCamera_.position[0], staticMeshEditorCamera_.position[1], staticMeshEditorCamera_.position[2] };
            const Vec3f cameraForward = GetCameraForward(staticMeshEditorCamera_.yawDegrees, staticMeshEditorCamera_.pitchDegrees);
            const Mat4f viewMatrix = LookAtLH(cameraPosition, cameraPosition + cameraForward, Vec3f{ 0.0f, 1.0f, 0.0f });
            const Mat4f projectionMatrix = PerspectiveFovLH(65.0f, std::max(0.001f, previewSize.x) / std::max(0.001f, previewSize.y), 0.02f, 1000.0f);
            const Mat4f viewProj = Multiply(projectionMatrix, viewMatrix);

            if (showEditorOverlays_)
            {
                for (float t = 0.2f; t < 1.0f; t += 0.2f)
                {
                    const float x = previewPos.x + previewSize.x * t;
                    const float y = previewPos.y + previewSize.y * t;
                    drawList->AddLine(ImVec2(x, previewPos.y), ImVec2(x, previewMax.y), IM_COL32(22, 30, 38, 255));
                    drawList->AddLine(ImVec2(previewPos.x, y), ImVec2(previewMax.x, y), IM_COL32(22, 30, 38, 255));
                }
            }

            auto project = [&](const Vec3f& point, ImVec2& out) -> bool
                {
                    return ProjectToViewport(point, viewProj, previewPos, previewSize, out);
                };

            if (staticMeshPreviewMode_ == StaticMeshPreviewMode::Solid && !preview.triangles.empty())
            {
                struct ProjectedTriangle
                {
                    ImVec2 p0{};
                    ImVec2 p1{};
                    ImVec2 p2{};
                    float depth = 0.0f;
                    float shade0 = 1.0f;
                    float shade1 = 1.0f;
                    float shade2 = 1.0f;
                };

                std::vector<ProjectedTriangle> projectedTriangles;
                projectedTriangles.reserve(preview.triangles.size());
                const Vec3f lightDir = Normalize(Vec3f{ -0.35f, 0.75f, -0.50f });
                auto shadeNormal = [&](const Vec3f& normal) -> float
                    {
                        const Vec3f normalizedNormal = Normalize(normal);
                        return 0.30f + std::max(0.0f, Dot(normalizedNormal, lightDir)) * 0.70f;
                    };
                for (const StaticMeshPreviewData::Triangle& triangle : preview.triangles)
                {
                    ImVec2 p0{};
                    ImVec2 p1{};
                    ImVec2 p2{};
                    if (!project(triangle.p0, p0) || !project(triangle.p1, p1) || !project(triangle.p2, p2))
                    {
                        continue;
                    }

                    const Vec4f viewP0 = TransformPoint(triangle.p0, viewMatrix);
                    const Vec4f viewP1 = TransformPoint(triangle.p1, viewMatrix);
                    const Vec4f viewP2 = TransformPoint(triangle.p2, viewMatrix);
                    projectedTriangles.push_back(ProjectedTriangle{
                        p0,
                        p1,
                        p2,
                        (viewP0.z + viewP1.z + viewP2.z) / 3.0f,
                        shadeNormal(triangle.n0),
                        shadeNormal(triangle.n1),
                        shadeNormal(triangle.n2) });
                }

                std::sort(projectedTriangles.begin(), projectedTriangles.end(), [](const ProjectedTriangle& left, const ProjectedTriangle& right)
                    {
                        return left.depth > right.depth;
                    });

                const ImDrawListFlags previousFlags = drawList->Flags;
                drawList->Flags &= ~ImDrawListFlags_AntiAliasedFill;
                const ImVec2 whitePixelUv = ImGui::GetFontTexUvWhitePixel();
                auto previewColor = [](float shade) -> ImU32
                    {
                        const int r = static_cast<int>(std::clamp(146.0f * shade + 22.0f, 0.0f, 255.0f));
                        const int g = static_cast<int>(std::clamp(151.0f * shade + 24.0f, 0.0f, 255.0f));
                        const int b = static_cast<int>(std::clamp(156.0f * shade + 28.0f, 0.0f, 255.0f));
                        return IM_COL32(r, g, b, 255);
                    };
                for (const ProjectedTriangle& triangle : projectedTriangles)
                {
                    drawList->PrimReserve(3, 3);
                    drawList->PrimVtx(triangle.p0, whitePixelUv, previewColor(triangle.shade0));
                    drawList->PrimVtx(triangle.p1, whitePixelUv, previewColor(triangle.shade1));
                    drawList->PrimVtx(triangle.p2, whitePixelUv, previewColor(triangle.shade2));
                }
                drawList->Flags = previousFlags;
            }
            else
            {
                for (const auto& edge : preview.edges)
                {
                    ImVec2 p0{};
                    ImVec2 p1{};
                    if (project(edge.first, p0) && project(edge.second, p1))
                    {
                        drawList->AddLine(p0, p1, IM_COL32(97, 205, 236, 190), 1.0f);
                    }
                }
            }

            auto drawLine3D = [&](const Vec3f& start, const Vec3f& end, ImU32 color, float thickness)
                {
                    ImVec2 p0{};
                    ImVec2 p1{};
                    if (project(start, p0) && project(end, p1))
                    {
                        drawList->AddLine(p0, p1, color, thickness);
                    }
                };

            auto drawBox = [&](const TransformState& transform, ImU32 color, float thickness)
                {
                    const Mat4f model = ComposeTransform(transform);
                    std::array<Vec3f, 8> corners{};
                    for (std::size_t index = 0; index < kUnitCubeCorners.size(); ++index)
                    {
                        corners[index] = ExtractPoint3(TransformPoint(kUnitCubeCorners[index], model));
                    }
                    for (const auto& edge : kCubeEdges)
                    {
                        drawLine3D(corners[edge[0]], corners[edge[1]], color, thickness);
                    }
                };

            auto drawSphere = [&](const TransformState& transform, ImU32 color, float thickness)
                {
                    const Mat4f model = ComposeTransform(transform);
                    constexpr int segments = 48;
                    auto pointOnCircle = [&](int axis, float angle) -> Vec3f
                        {
                            const float c = std::cos(angle) * 0.5f;
                            const float s = std::sin(angle) * 0.5f;
                            if (axis == 0) { return Vec3f{ 0.0f, c, s }; }
                            if (axis == 1) { return Vec3f{ c, 0.0f, s }; }
                            return Vec3f{ c, s, 0.0f };
                        };

                    for (int axis = 0; axis < 3; ++axis)
                    {
                        Vec3f previous = ExtractPoint3(TransformPoint(pointOnCircle(axis, 0.0f), model));
                        for (int segment = 1; segment <= segments; ++segment)
                        {
                            const float angle = (static_cast<float>(segment) / static_cast<float>(segments)) * 6.28318530718f;
                            const Vec3f current = ExtractPoint3(TransformPoint(pointOnCircle(axis, angle), model));
                            drawLine3D(previous, current, color, thickness);
                            previous = current;
                        }
                    }
                };

            auto drawCapsule = [&](const MeshCollisionSettings& settings, ImU32 color, float thickness)
                {
                    TransformState transform{};
                    transform.position = settings.customBoxCenter;
                    transform.rotation = settings.customShapeRotation;
                    transform.scale = { 1.0f, 1.0f, 1.0f };
                    const Mat4f model = ComposeTransform(transform);
                    const float radius = std::max(0.025f, settings.customCapsuleRadius);
                    const float halfHeight = std::max(0.0f, settings.customCapsuleHalfHeight);
                    constexpr int segments = 32;

                    auto tx = [&](const Vec3f& point)
                        {
                            return ExtractPoint3(TransformPoint(point, model));
                        };

                    for (int segment = 0; segment < segments; ++segment)
                    {
                        const float a0 = (static_cast<float>(segment) / static_cast<float>(segments)) * 6.28318530718f;
                        const float a1 = (static_cast<float>(segment + 1) / static_cast<float>(segments)) * 6.28318530718f;
                        drawLine3D(tx(Vec3f{ std::cos(a0) * radius, halfHeight, std::sin(a0) * radius }),
                            tx(Vec3f{ std::cos(a1) * radius, halfHeight, std::sin(a1) * radius }), color, thickness);
                        drawLine3D(tx(Vec3f{ std::cos(a0) * radius, -halfHeight, std::sin(a0) * radius }),
                            tx(Vec3f{ std::cos(a1) * radius, -halfHeight, std::sin(a1) * radius }), color, thickness);
                    }

                    for (int side = 0; side < 4; ++side)
                    {
                        const float angle = (static_cast<float>(side) / 4.0f) * 6.28318530718f;
                        drawLine3D(tx(Vec3f{ std::cos(angle) * radius, -halfHeight, std::sin(angle) * radius }),
                            tx(Vec3f{ std::cos(angle) * radius, halfHeight, std::sin(angle) * radius }), color, thickness);
                    }

                    const Vec3f topCenter = tx(Vec3f{ 0.0f, halfHeight, 0.0f });
                    const Vec3f bottomCenter = tx(Vec3f{ 0.0f, -halfHeight, 0.0f });
                    drawSphere(TransformState{ { topCenter.x, topCenter.y, topCenter.z }, settings.customShapeRotation, { radius * 2.0f, radius * 2.0f, radius * 2.0f } }, color, thickness);
                    drawSphere(TransformState{ { bottomCenter.x, bottomCenter.y, bottomCenter.z }, settings.customShapeRotation, { radius * 2.0f, radius * 2.0f, radius * 2.0f } }, color, thickness);
                };

            ImU32 collisionTextColor = IM_COL32(154, 168, 180, 255);
            if (collisionSettings.mode == MeshCollisionMode::SimpleBox)
            {
                const Bounds3f& meshBounds = statsReady && stats.localBounds.valid ? stats.localBounds : preview.bounds;
                TransformState boundsTransform{};
                boundsTransform.position =
                {
                    (meshBounds.min.x + meshBounds.max.x) * 0.5f,
                    (meshBounds.min.y + meshBounds.max.y) * 0.5f,
                    (meshBounds.min.z + meshBounds.max.z) * 0.5f
                };
                boundsTransform.scale =
                {
                    std::max(0.05f, meshBounds.max.x - meshBounds.min.x),
                    std::max(0.05f, meshBounds.max.y - meshBounds.min.y),
                    std::max(0.05f, meshBounds.max.z - meshBounds.min.z)
                };
                drawBox(boundsTransform, IM_COL32(86, 235, 158, 245), 2.5f);
                collisionTextColor = IM_COL32(130, 245, 182, 255);
            }
            else if (collisionSettings.mode == MeshCollisionMode::CustomBox)
            {
                drawBox(CustomCollisionTransform(collisionSettings), IM_COL32(255, 146, 74, 245), 2.5f);
                collisionTextColor = IM_COL32(255, 176, 112, 255);
            }
            else if (collisionSettings.mode == MeshCollisionMode::CustomSphere)
            {
                drawSphere(CustomCollisionTransform(collisionSettings), IM_COL32(255, 146, 74, 245), 2.5f);
                collisionTextColor = IM_COL32(255, 176, 112, 255);
            }
            else if (collisionSettings.mode == MeshCollisionMode::CustomCapsule)
            {
                drawCapsule(collisionSettings, IM_COL32(255, 146, 74, 245), 2.5f);
                collisionTextColor = IM_COL32(255, 176, 112, 255);
            }
            else if (collisionSettings.mode == MeshCollisionMode::ComplexMesh
                && staticMeshPreviewMode_ == StaticMeshPreviewMode::Wireframe)
            {
                for (const auto& edge : preview.edges)
                {
                    ImVec2 p0{};
                    ImVec2 p1{};
                    if (project(edge.first, p0) && project(edge.second, p1))
                    {
                        drawList->AddLine(p0, p1, IM_COL32(82, 240, 146, 210), 1.8f);
                    }
                }
                collisionTextColor = IM_COL32(130, 245, 182, 255);
            }

            bool collisionChanged = false;
            const bool canSubmitStaticMeshGizmo = showEditorOverlays_ && (previewHovered || staticMeshEditorGizmoActive_);
            if (canSubmitStaticMeshGizmo && IsCustomCollisionMode(collisionSettings.mode))
            {
                const MeshCollisionSettings settingsBeforeGizmo = collisionSettings;
                float view[16]{};
                float projection[16]{};
                float model[16]{};
                ToColumnMajorMatrix(viewMatrix, view);
                ToColumnMajorMatrix(projectionMatrix, projection);
                ToColumnMajorMatrix(ComposeTransform(CustomCollisionTransform(collisionSettings)), model);

                ImGuizmo::SetOrthographic(false);
                ImGuizmo::SetDrawlist(drawList);
                ImGuizmo::SetRect(previewPos.x, previewPos.y, previewSize.x, previewSize.y);
                ImGuizmo::Enable(true);
                ImGuizmo::AllowAxisFlip(false);
                ImGuizmo::PushID("StaticMeshEditorGizmo");
                ImGuizmo::PushID(relativePath.c_str());
                ImGuizmo::Manipulate(view, projection, CurrentImGuizmoOperation(), ImGuizmo::LOCAL, model);
                if (ImGuizmo::IsUsing())
                {
                    staticMeshEditorGizmoActive_ = true;
                    BeginStaticMeshEditorEditTransaction(relativePath, settingsBeforeGizmo);
                    ApplyCustomCollisionTransform(collisionSettings, TransformFromColumnMajorMatrix(model));
                    collisionChanged = true;
                }
                else
                {
                    staticMeshEditorGizmoActive_ = false;
                }
                ImGuizmo::PopID();
                ImGuizmo::PopID();
            }
            else
            {
                staticMeshEditorGizmoActive_ = false;
            }

            if (collisionChanged)
            {
                SaveMeshCollisionSettings(relativePath, collisionSettings);
                RebuildPhysicsBodiesIfPlaying();
                MarkProjectDirty();
            }

            char label[160];
            std::snprintf(label, sizeof(label), "%llu tris  |  %llu verts",
                static_cast<unsigned long long>(stats.triangleCount),
                static_cast<unsigned long long>(stats.vertexCount));
            drawList->AddText(ImVec2(previewPos.x + 14.0f, previewPos.y + 12.0f), IM_COL32(224, 232, 238, 255), label);

            char collisionLabel[160];
            std::snprintf(collisionLabel, sizeof(collisionLabel), "Collision: %s", MeshCollisionModeLabel(collisionSettings.mode));
            drawList->AddText(ImVec2(previewPos.x + 14.0f, previewMax.y - 28.0f), collisionTextColor, collisionLabel);
        }

        void DrawStaticMeshDetailsPane(const std::string& relativePath, const StaticMeshAssetStats& stats, bool statsReady)
        {
            ImGui::TextDisabled("Details");
            ImGui::Separator();

            if (statsReady)
            {
                ImGui::Text("Triangles: %llu", static_cast<unsigned long long>(stats.triangleCount));
                ImGui::Text("Vertices: %llu", static_cast<unsigned long long>(stats.vertexCount));
                ImGui::Text("Submeshes: %zu", stats.submeshCount);
                if (stats.localBounds.valid)
                {
                    ImGui::Text("Bounds Min: %.3f, %.3f, %.3f", stats.localBounds.min.x, stats.localBounds.min.y, stats.localBounds.min.z);
                    ImGui::Text("Bounds Max: %.3f, %.3f, %.3f", stats.localBounds.max.x, stats.localBounds.max.y, stats.localBounds.max.z);
                }
            }
            else
            {
                ImGui::TextDisabled("Mesh stats are not loaded yet.");
                if (!stats.error.empty())
                {
                    ImGui::TextWrapped("%s", stats.error.c_str());
                }
            }

            MeshCollisionSettings& collisionSettings = MeshCollisionSettingsForAsset(relativePath);
            const MeshCollisionSettings settingsBeforeEdit = collisionSettings;
            bool settingsChanged = false;

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::TextDisabled("Defaults");
            settingsChanged = DrawShaderPathSelector(collisionSettings.defaultShaderPath, "Default Shader", "##StaticMeshDefaultShader", false) || settingsChanged;
            ImGui::TextUnformatted("Default Scale");
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::DragFloat3("##StaticMeshDefaultScale", collisionSettings.defaultScale.data(), 0.02f, 0.05f, 100.0f, "%.2f"))
            {
                for (float& scale : collisionSettings.defaultScale)
                {
                    scale = std::max(0.05f, scale);
                }
                settingsChanged = true;
            }

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::TextDisabled("Scene");
            if (ImGui::Button("Add Instance To Scene"))
            {
                AddStaticMeshNode(relativePath);
            }

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::TextDisabled("Collision");
            bool collisionChanged = false;

            auto setCollisionMode = [&](MeshCollisionMode mode)
                {
                    if (collisionSettings.mode != mode)
                    {
                        collisionSettings.mode = mode;
                        collisionChanged = true;
                    }
                };

            if (ImGui::Button("No Collision"))
            {
                setCollisionMode(MeshCollisionMode::None);
            }
            ImGui::SameLine();
            if (ImGui::Button("Simple Bounds"))
            {
                setCollisionMode(MeshCollisionMode::SimpleBox);
            }
            if (ImGui::Button("Custom Box"))
            {
                setCollisionMode(MeshCollisionMode::CustomBox);
            }
            ImGui::SameLine();
            if (ImGui::Button("Custom Sphere"))
            {
                setCollisionMode(MeshCollisionMode::CustomSphere);
            }
            if (ImGui::Button("Custom Capsule"))
            {
                setCollisionMode(MeshCollisionMode::CustomCapsule);
            }
            ImGui::SameLine();
            if (ImGui::Button("Complex Mesh"))
            {
                setCollisionMode(MeshCollisionMode::ComplexMesh);
            }

            if (ImGui::BeginCombo("Collision Mode", MeshCollisionModeLabel(collisionSettings.mode)))
            {
                for (int option = 0; option <= 5; ++option)
                {
                    const MeshCollisionMode mode = static_cast<MeshCollisionMode>(option);
                    const bool selected = collisionSettings.mode == mode;
                    if (ImGui::Selectable(MeshCollisionModeLabel(mode), selected))
                    {
                        collisionSettings.mode = mode;
                        collisionChanged = true;
                    }
                    if (selected)
                    {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }

            if (statsReady && stats.localBounds.valid && ImGui::Button("Copy Mesh Bounds To Custom Box"))
            {
                collisionSettings.mode = MeshCollisionMode::CustomBox;
                collisionSettings.customBoxCenter =
                {
                    (stats.localBounds.min.x + stats.localBounds.max.x) * 0.5f,
                    (stats.localBounds.min.y + stats.localBounds.max.y) * 0.5f,
                    (stats.localBounds.min.z + stats.localBounds.max.z) * 0.5f
                };
                collisionSettings.customBoxHalfExtent =
                {
                    std::max(0.025f, (stats.localBounds.max.x - stats.localBounds.min.x) * 0.5f),
                    std::max(0.025f, (stats.localBounds.max.y - stats.localBounds.min.y) * 0.5f),
                    std::max(0.025f, (stats.localBounds.max.z - stats.localBounds.min.z) * 0.5f)
                };
                collisionChanged = true;
            }

            if (IsCustomCollisionMode(collisionSettings.mode))
            {
                ImGui::TextUnformatted("Custom Shape Center Offset");
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::DragFloat3("##CustomShapeCenter", collisionSettings.customBoxCenter.data(), 0.025f, -10000.0f, 10000.0f, "%.3f"))
                {
                    collisionChanged = true;
                }

                ImGui::TextUnformatted("Custom Shape Rotation");
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::DragFloat3("##CustomShapeRotation", collisionSettings.customShapeRotation.data(), 0.25f, -360.0f, 360.0f, "%.1f deg"))
                {
                    collisionChanged = true;
                }
            }

            if (collisionSettings.mode == MeshCollisionMode::CustomBox)
            {
                ImGui::TextUnformatted("Custom Box Half Extent");
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::DragFloat3("##CustomBoxHalfExtent", collisionSettings.customBoxHalfExtent.data(), 0.025f, 0.025f, 10000.0f, "%.3f"))
                {
                    for (float& extent : collisionSettings.customBoxHalfExtent)
                    {
                        extent = std::max(0.025f, extent);
                    }
                    collisionChanged = true;
                }

                if (ImGui::Button("Reset Custom Box"))
                {
                    collisionSettings.customBoxCenter = { 0.0f, 0.0f, 0.0f };
                    collisionSettings.customBoxHalfExtent = { 0.5f, 0.5f, 0.5f };
                    collisionChanged = true;
                }
                ImGui::SameLine();
                if (statsReady && stats.localBounds.valid && ImGui::Button("Fit To Mesh Bounds"))
                {
                    collisionSettings.customBoxCenter =
                    {
                        (stats.localBounds.min.x + stats.localBounds.max.x) * 0.5f,
                        (stats.localBounds.min.y + stats.localBounds.max.y) * 0.5f,
                        (stats.localBounds.min.z + stats.localBounds.max.z) * 0.5f
                    };
                    collisionSettings.customBoxHalfExtent =
                    {
                        std::max(0.025f, (stats.localBounds.max.x - stats.localBounds.min.x) * 0.5f),
                        std::max(0.025f, (stats.localBounds.max.y - stats.localBounds.min.y) * 0.5f),
                        std::max(0.025f, (stats.localBounds.max.z - stats.localBounds.min.z) * 0.5f)
                    };
                    collisionChanged = true;
                }
            }
            else if (collisionSettings.mode == MeshCollisionMode::CustomSphere)
            {
                ImGui::TextUnformatted("Custom Sphere Radius");
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::DragFloat("##CustomSphereRadius", &collisionSettings.customSphereRadius, 0.025f, 0.025f, 10000.0f, "%.3f"))
                {
                    collisionSettings.customSphereRadius = std::max(0.025f, collisionSettings.customSphereRadius);
                    collisionChanged = true;
                }
            }
            else if (collisionSettings.mode == MeshCollisionMode::CustomCapsule)
            {
                ImGui::TextUnformatted("Custom Capsule Radius");
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::DragFloat("##CustomCapsuleRadius", &collisionSettings.customCapsuleRadius, 0.025f, 0.025f, 10000.0f, "%.3f"))
                {
                    collisionSettings.customCapsuleRadius = std::max(0.025f, collisionSettings.customCapsuleRadius);
                    collisionChanged = true;
                }

                ImGui::TextUnformatted("Custom Capsule Half Height");
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::DragFloat("##CustomCapsuleHalfHeight", &collisionSettings.customCapsuleHalfHeight, 0.025f, 0.0f, 10000.0f, "%.3f"))
                {
                    collisionSettings.customCapsuleHalfHeight = std::max(0.0f, collisionSettings.customCapsuleHalfHeight);
                    collisionChanged = true;
                }
            }

            if (collisionSettings.mode == MeshCollisionMode::ComplexMesh)
            {
                ImGui::TextWrapped("Complex mesh collision is used for static mesh instances. Simulated instances fall back to box collision because Jolt mesh shapes must be static.");
            }
            else if (collisionSettings.mode == MeshCollisionMode::None)
            {
                ImGui::TextWrapped("Instances of this mesh create no physics collision body until you choose a collision mode for the mesh asset.");
            }
            else if (collisionSettings.mode == MeshCollisionMode::SimpleBox)
            {
                ImGui::TextWrapped("Simple bounds uses the imported mesh bounds and follows instance transform scale.");
            }
            else if (collisionSettings.mode == MeshCollisionMode::CustomBox)
            {
                ImGui::TextWrapped("Custom boxes use the center offset and half extent above, then scale with each placed instance.");
            }
            else if (collisionSettings.mode == MeshCollisionMode::CustomSphere)
            {
                ImGui::TextWrapped("Custom spheres use the center, rotation, and radius above, then scale with each placed instance.");
            }
            else if (collisionSettings.mode == MeshCollisionMode::CustomCapsule)
            {
                ImGui::TextWrapped("Custom capsules use the center, rotation, radius, and half height above, then scale with each placed instance.");
            }

            if (collisionChanged || settingsChanged)
            {
                BeginStaticMeshEditorEditTransaction(relativePath, settingsBeforeEdit);
                SaveMeshCollisionSettings(relativePath, collisionSettings);
                if (collisionChanged)
                {
                    RebuildPhysicsBodiesIfPlaying();
                }
                MarkProjectDirty();
            }
        }

        void DrawStaticMeshEditorWindow(float deltaSeconds)
        {
            if (!staticMeshEditorOpen_)
            {
                return;
            }

            if (viewportDockId_ != 0)
            {
                ImGui::SetNextWindowDockID(viewportDockId_, ImGuiCond_FirstUseEver);
            }

            bool open = staticMeshEditorOpen_;
            const bool visible = ImGui::Begin("Static Mesh Editor", &open);
            staticMeshEditorOpen_ = open;
            if (!staticMeshEditorOpen_ || !visible)
            {
                staticMeshPreviewCameraActive_ = false;
                staticMeshEditorGizmoActive_ = false;
                if (GetCapture() == hwnd_)
                {
                    ReleaseCapture();
                }
                ImGui::End();
                return;
            }

            if (staticMeshEditorAssetPath_.empty())
            {
                ImGui::TextDisabled("No static mesh asset open.");
                ImGui::End();
                return;
            }

            const std::filesystem::path assetPath(staticMeshEditorAssetPath_);
            ImGui::TextDisabled("Static Mesh");
            ImGui::Separator();
            ImGui::Text("Asset: %s", assetPath.filename().generic_string().c_str());
            ImGui::TextDisabled("%s", staticMeshEditorAssetPath_.c_str());
            ImGui::Spacing();

            StaticMeshAssetStats stats{};
            const bool statsReady = renderer_.TryGetStaticMeshStats(currentProject_.ContentPath(), staticMeshEditorAssetPath_, stats);
            const float availableWidth = ImGui::GetContentRegionAvail().x;
            const float detailsWidth = std::clamp(availableWidth * 0.34f, 320.0f, 460.0f);
            const float previewWidth = std::max(240.0f, availableWidth - detailsWidth - ImGui::GetStyle().ItemSpacing.x);
            const float paneHeight = std::max(360.0f, ImGui::GetContentRegionAvail().y);

            ImGui::BeginChild("##StaticMeshPreviewPane", ImVec2(previewWidth, paneHeight), true);
            DrawStaticMeshPreviewPane(staticMeshEditorAssetPath_, stats, statsReady, deltaSeconds);
            ImGui::EndChild();

            ImGui::SameLine();
            ImGui::BeginChild("##StaticMeshDetailsPane", ImVec2(0.0f, paneHeight), true);
            DrawStaticMeshDetailsPane(staticMeshEditorAssetPath_, stats, statsReady);
            ImGui::EndChild();

            ImGui::End();
        }

        void DrawContentDrawer(const ImVec2& pos, const ImVec2& size)
        {
            const float animatedHeight = size.y;

            ImGui::SetNextWindowPos(pos);
            ImGui::SetNextWindowSize(ImVec2(size.x, animatedHeight));

            constexpr ImGuiWindowFlags drawerFlags =
                ImGuiWindowFlags_NoTitleBar |
                ImGuiWindowFlags_NoCollapse |
                ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoMove |
                ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_NoBringToFrontOnFocus |
                ImGuiWindowFlags_NoNavFocus |
                ImGuiWindowFlags_NoDocking |
                ImGuiWindowFlags_NoScrollbar |
                ImGuiWindowFlags_NoScrollWithMouse;

            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
            ImGui::Begin("##ContentDrawer", nullptr, drawerFlags);
            ImGui::PopStyleVar(2);

            ImGui::TextUnformatted("Content Drawer");
            ImGui::SameLine();
            ImGui::TextDisabled("Ctrl+Space");
            ImGui::SameLine();
            ImGui::TextDisabled(contentDrawerOpen_ ? "Open" : "Closed");
            ImGui::SameLine();
            ImGui::TextDisabled("|");
            ImGui::SameLine();
            const std::string rootLabel = assetDatabase_.Root().empty()
                ? std::string("<unset>")
                : assetDatabase_.Root().generic_string();
            ImGui::TextDisabled("Root: %s", rootLabel.c_str());
            ImGui::Separator();

            if (contentDrawerAnimation_ > 0.35f)
            {
                ImGui::PushItemWidth(-1.0f);
                if (ImGui::InputTextWithHint("##ContentSearch", "Search content", contentSearch_.data(), contentSearch_.size()))
                {
                    MarkProjectDirty();
                }
                ImGui::PopItemWidth();

                const std::size_t entryCount = assetDatabase_.EntryCount();
                const bool hasSelection = selectedContentItem_ < static_cast<int>(entryCount);
                if (!hasSelection && entryCount > 0)
                {
                    selectedContentItem_ = 0;
                }

                if (ImGui::BeginChild("##ContentBrowser", ImVec2(0.0f, 0.0f), false))
                {
                    const std::string drawerRootLabel = assetDatabase_.Root().empty()
                        ? std::string("<unset>")
                        : assetDatabase_.Root().generic_string();
                    ImGui::TextDisabled("Asset Browser");
                    ImGui::SameLine();
                    ImGui::TextDisabled("|");
                    ImGui::SameLine();
                    ImGui::TextDisabled("Root: %s", drawerRootLabel.c_str());
                    ImGui::Separator();

                    const std::filesystem::path contentRoot = currentProject_.ContentPath();
                    std::filesystem::path currentFolderPath = CurrentContentFolderPath();
                    std::error_code folderEc;
                    if (!contentRoot.empty()
                        && (!std::filesystem::exists(currentFolderPath, folderEc) || !std::filesystem::is_directory(currentFolderPath, folderEc)))
                    {
                        contentFolder_.clear();
                        currentFolderPath = currentProject_.ContentPath();
                    }

                    if (ImGui::Button("Refresh"))
                    {
                        assetDatabase_.Refresh();
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("Import..."))
                    {
                        ImportFilesIntoProject();
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("New Folder"))
                    {
                        OpenCreateFolderPopup();
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("Create Shader"))
                    {
                        OpenCreateShaderPopup();
                    }
                    ImGui::SameLine();
                    ImGui::TextDisabled("Assets: %zu", entryCount);
                    ImGui::SameLine();
                    ImGui::TextDisabled("|");
                    ImGui::SameLine();
                    ImGui::TextDisabled("Pending: %llu", static_cast<unsigned long long>(assetDatabase_.PendingLoads()));
                    ImGui::SameLine();
                    ImGui::TextDisabled("|");
                    ImGui::SameLine();
                    ImGui::TextDisabled("Right-click empty space for import or folder creation.");
                    ImGui::SameLine();
                    ImGui::TextDisabled("|");
                    ImGui::SameLine();
                    ImGui::TextDisabled("Create shaders here, then assign them in a mesh inspector.");

                    ImGui::Spacing();
                    if (!contentFolder_.empty())
                    {
                        if (ImGui::Button("Up"))
                        {
                            std::filesystem::path parent = std::filesystem::path(contentFolder_).parent_path();
                            SetContentFolder(parent.generic_string());
                        }
                        ImGui::SameLine();
                    }
                    ImGui::TextDisabled("Folder: /%s", contentFolder_.empty() ? "" : contentFolder_.c_str());
                    ImGui::Spacing();

                    visibleContentFolders_.clear();
                    visibleContentAssets_.clear();
                    visibleContentAssets_.reserve(entryCount);
                    const std::string queryTextLower = ToLowerAsciiCopy(contentSearch_.data());
                    if (!currentFolderPath.empty() && std::filesystem::exists(currentFolderPath, folderEc) && std::filesystem::is_directory(currentFolderPath, folderEc))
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

                    ImGui::BeginChild("##ContentSplit", ImVec2(0.0f, 0.0f), false);

                    ImGui::BeginChild("##ContentFilters", ImVec2(180.0f, 0.0f), true);
                    ImGui::TextDisabled("Categories");
                    ImGui::Separator();
                    auto categoryButton = [&](const char* label, ContentCategory category)
                        {
                            const bool selected = contentCategory_ == category;
                            if (ImGui::Selectable(label, selected))
                            {
                                contentCategory_ = category;
                            }
                        };

                    categoryButton("All", ContentCategory::All);
                    categoryButton("Meshes", ContentCategory::Meshes);
                    categoryButton("Textures", ContentCategory::Textures);
                    categoryButton("Audio", ContentCategory::Audio);
                    categoryButton("Data", ContentCategory::Data);
                    categoryButton("Materials", ContentCategory::Materials);
                    categoryButton("Other", ContentCategory::Other);

                    ImGui::Spacing();
                    ImGui::Separator();
                    ImGui::TextDisabled("View");
                    ImGui::TextWrapped("Cards on the right show file name, type, size, and status.");
                    ImGui::TextWrapped("Import copies files into the current project's Content folder.");
                    ImGui::EndChild();

                    ImGui::SameLine();

                    ImGui::BeginChild("##ContentGrid", ImVec2(0.0f, 0.0f), true);
                    ImGui::TextDisabled("Assets");
                    ImGui::SameLine();
                    ImGui::TextDisabled("(%zu visible)", visibleContentFolders_.size() + visibleContentAssets_.size());
                    ImGui::Separator();

                    const float cardWidth = 220.0f;
                    const float cardHeight = 104.0f;
                    const float cardSpacing = 12.0f;
                    const float gridWidth = ImGui::GetContentRegionAvail().x;
                    const int columns = std::max(1, static_cast<int>((gridWidth + cardSpacing) / (cardWidth + cardSpacing)));

                    if (ImGui::BeginPopupContextWindow("##ContentGridContext", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
                    {
                        if (ImGui::MenuItem("Import Files..."))
                        {
                            ImportFilesIntoProject();
                        }
                        if (ImGui::MenuItem("Create Folder"))
                        {
                            OpenCreateFolderPopup();
                        }
                        if (ImGui::MenuItem("Create Shader"))
                        {
                            OpenCreateShaderPopup();
                        }
                        if (ImGui::MenuItem("Refresh"))
                        {
                            assetDatabase_.Refresh();
                        }
                        ImGui::EndPopup();
                    }

                    DrawCreateFolderPopup();
                    DrawCreateShaderPopup();

                    if (visibleContentFolders_.empty() && visibleContentAssets_.empty())
                    {
                        ImGui::Spacing();
                        ImGui::TextDisabled("No assets found in this category.");
                        ImGui::TextWrapped("Right-click here or press Import to copy files into the project.");
                    }
                    else
                    {
                        ImDrawList* drawList = ImGui::GetWindowDrawList();
                        const ImU32 cardFill = IM_COL32(14, 19, 26, 255);
                        const ImU32 cardHover = IM_COL32(20, 29, 40, 255);
                        const ImU32 cardSelected = IM_COL32(34, 58, 76, 255);
                        const ImU32 cardBorder = IM_COL32(70, 90, 110, 255);
                        const ImU32 accent = IM_COL32(82, 192, 230, 255);
                        const ImU32 text = IM_COL32(230, 236, 242, 255);
                        const ImU32 subtle = IM_COL32(144, 159, 170, 255);

                        for (std::size_t i = 0; i < visibleContentFolders_.size(); ++i)
                        {
                            const std::string& relativeFolder = visibleContentFolders_[i].first;
                            const std::string& folderName = visibleContentFolders_[i].second;

                            if (i % static_cast<std::size_t>(columns) != 0)
                            {
                                ImGui::SameLine(0.0f, cardSpacing);
                            }

                            ImGui::PushID(("folder:" + relativeFolder).c_str());
                            ImGui::InvisibleButton("##FolderCard", ImVec2(cardWidth, cardHeight));
                            const bool hovered = ImGui::IsItemHovered();
                            const bool doubleClicked = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && hovered;
                            const ImVec2 min = ImGui::GetItemRectMin();
                            const ImVec2 max = ImGui::GetItemRectMax();

                            drawList->AddRectFilled(min, max, hovered ? cardHover : cardFill, 8.0f);
                            drawList->AddRect(min, max, cardBorder, 8.0f, 0, 1.0f);
                            drawList->AddText(ImVec2(min.x + 10.0f, min.y + 10.0f), accent, folderName.c_str());
                            drawList->AddText(ImVec2(min.x + 10.0f, min.y + 34.0f), text, "Folder | Open");
                            drawList->AddText(ImVec2(min.x + 10.0f, min.y + 52.0f), subtle, "Double-click to enter");
                            drawList->AddText(ImVec2(min.x + 10.0f, min.y + 70.0f), subtle, relativeFolder.c_str());

                            if (hovered)
                            {
                                ImGui::SetTooltip("%s", relativeFolder.c_str());
                            }
                            if (doubleClicked)
                            {
                                SetContentFolder(relativeFolder);
                            }

                            ImGui::PopID();
                        }

                        for (std::size_t i = 0; i < visibleContentAssets_.size(); ++i)
                        {
                            const std::size_t layoutIndex = visibleContentFolders_.size() + i;
                            const std::size_t index = visibleContentAssets_[i].first;
                            const Neo::Core::AssetRecord& asset = visibleContentAssets_[i].second;

                            if (layoutIndex % static_cast<std::size_t>(columns) != 0)
                            {
                                ImGui::SameLine(0.0f, cardSpacing);
                            }

                            ImGui::PushID(static_cast<int>(index));
                            ImGui::InvisibleButton("##AssetCard", ImVec2(cardWidth, cardHeight));
                            const bool hovered = ImGui::IsItemHovered();
                            const bool clicked = ImGui::IsItemClicked();
                            const bool doubleClicked = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && hovered;
                            const bool selected = selectedContentItem_ == static_cast<int>(index);
                            const ImVec2 min = ImGui::GetItemRectMin();
                            const ImVec2 max = ImGui::GetItemRectMax();

                            const ImU32 fill = selected ? cardSelected : (hovered ? cardHover : cardFill);
                            drawList->AddRectFilled(min, max, fill, 8.0f);
                            drawList->AddRect(min, max, cardBorder, 8.0f, 0, 1.0f);
                            drawList->AddText(ImVec2(min.x + 10.0f, min.y + 10.0f), accent, asset.fileName.c_str());

                            char detailsBuffer[256];
                            std::snprintf(detailsBuffer, sizeof(detailsBuffer), "%s | %s", asset.type.c_str(), asset.status.c_str());
                            drawList->AddText(ImVec2(min.x + 10.0f, min.y + 34.0f), text, detailsBuffer);

                            drawList->AddText(ImVec2(min.x + 10.0f, min.y + 52.0f), subtle, asset.sizeLabel.c_str());
                            drawList->AddText(ImVec2(min.x + 10.0f, min.y + 70.0f), subtle, asset.relativePath.c_str());

                            if (hovered)
                            {
                                ImGui::SetTooltip("%s", asset.relativePath.c_str());
                            }
                            if (clicked)
                            {
                                selectedContentItem_ = static_cast<int>(index);
                                MarkProjectDirty();
                            }
                            if (asset.type == "Mesh" && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
                            {
                                ImGui::SetDragDropPayload("NEO_MESH_ASSET", asset.relativePath.c_str(), asset.relativePath.size() + 1);
                                ImGui::Text("Add %s", asset.fileName.c_str());
                                ImGui::TextDisabled("%s", asset.relativePath.c_str());
                                ImGui::EndDragDropSource();
                            }
                            if (doubleClicked && asset.type == "Mesh")
                            {
                                OpenStaticMeshEditor(asset.relativePath);
                            }
                            if (ImGui::BeginPopupContextItem("##AssetContext"))
                            {
                                if (asset.type == "Mesh")
                                {
                                    if (ImGui::MenuItem("Open Static Mesh Editor"))
                                    {
                                        OpenStaticMeshEditor(asset.relativePath);
                                    }
                                    if (ImGui::MenuItem("Add Instance To Scene"))
                                    {
                                        AddStaticMeshNode(asset.relativePath);
                                    }
                                }
                                else if (asset.type == "Source Mesh")
                                {
                                    if (ImGui::MenuItem("Convert To .neo-mesh"))
                                    {
                                        QueueMeshNativeConversion(asset.path);
                                    }
                                    if (ImGui::MenuItem("Export Source Mesh..."))
                                    {
                                        ExportAssetToFolder(asset);
                                    }
                                }
                                else
                                {
                                    if (ImGui::MenuItem("Export Asset..."))
                                    {
                                        ExportAssetToFolder(asset);
                                    }
                                }

                                if (asset.type == "Mesh")
                                {
                                    ImGui::Separator();
                                    if (ImGui::MenuItem("Export Native Mesh..."))
                                    {
                                        ExportAssetToFolder(asset);
                                    }
                                }
                                ImGui::EndPopup();
                            }

                            ImGui::PopID();
                        }
                    }

                    ImGui::EndChild();
                    ImGui::EndChild();

                    ImGui::Separator();
                    ImGui::TextDisabled("This drawer now acts as the project asset browser and import entry point.");
                }
                ImGui::EndChild();
            }
            else
            {
                ImGui::TextDisabled("Press Ctrl+Space to open the content drawer.");
            }

            ImGui::End();
        }

        LRESULT HandleMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
        {
            if (renderer_.HandleMessage(hwnd, message, wParam, lParam))
            {
                return 1;
            }

            switch (message)
            {
            case WM_SIZE:
                if (wParam != SIZE_MINIMIZED)
                {
                    clientWidth_ = LOWORD(lParam);
                    clientHeight_ = HIWORD(lParam);
                    renderer_.HandleResize(clientWidth_, clientHeight_);
                }
                return 0;

            case WM_PAINT:
            {
                PAINTSTRUCT ps{};
                BeginPaint(hwnd, &ps);
                EndPaint(hwnd, &ps);
            }
            return 0;

            case WM_DESTROY:
                PostQuitMessage(0);
                return 0;

            default:
                return DefWindowProc(hwnd, message, wParam, lParam);
            }
        }

        static LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
        {
            EngineAppImpl* app = nullptr;

            if (message == WM_NCCREATE)
            {
                auto* createParams = reinterpret_cast<CREATESTRUCTW*>(lParam);
                app = static_cast<EngineAppImpl*>(createParams->lpCreateParams);
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
                app->hwnd_ = hwnd;
            }
            else
            {
                app = reinterpret_cast<EngineAppImpl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            }

            if (app != nullptr)
            {
                return app->HandleMessage(hwnd, message, wParam, lParam);
            }

            return DefWindowProc(hwnd, message, wParam, lParam);
        }

        struct CachedSelectionOutline
        {
            std::string assetPath{};
            TransformState transform{};
            std::array<float, 3> cameraPosition{};
            float cameraYaw = 0.0f;
            float cameraPitch = 0.0f;
            ImVec2 canvasPos{};
            ImVec2 canvasSize{};
            std::vector<ImVec2> hull{};
            bool valid = false;
        };

        HWND hwnd_ = nullptr;
        UINT clientWidth_ = 1280;
        UINT clientHeight_ = 720;
        bool showDemoWindow_ = false;
        bool shutDown_ = false;
        AppMode mode_ = AppMode::Launcher;
        bool projectLoadActive_ = false;
        float projectLoadElapsed_ = 0.0f;
        float projectLoadStageTime_ = 0.0f;
        float projectLoadProgress_ = 0.0f;
        std::string projectLoadMessage_ = {};
        std::size_t projectLoadStage_ = 0;
        std::size_t projectLoadShaderCompileCount_ = 0;
        bool contentDrawerOpen_ = false;
        bool projectDirty_ = false;
        ViewportMode viewportMode_ = ViewportMode::Edit;
        GizmoMode gizmoMode_ = GizmoMode::Translate;
        bool showEditorOverlays_ = true;
        bool viewportCameraActive_ = false;
        POINT viewportCameraAnchorScreen_{};
        bool simulationPaused_ = false;
        float contentDrawerAnimation_ = 0.0f;
        float rightSidebarWidth_ = 430.0f;
        float inspectorHeight_ = 280.0f;
        StatsDisplayMode statsDisplayMode_ = StatsDisplayMode::Fps;
        float smoothedFrameMs_ = 0.0f;
        float smoothedFrameFps_ = 0.0f;
        std::vector<ImVec2> selectionOutlineProjectedScratch_{};
        std::vector<ImVec2> selectionOutlineHullScratch_{};
        std::vector<CachedSelectionOutline> selectionOutlineCache_{};
        bool dockLayoutInitialized_ = false;
        ImGuiID viewportDockId_ = 0;
        float saveStatusTimer_ = 0.0f;
        std::string saveStatusMessage_{};
        LauncherSection launcherSection_ = LauncherSection::Projects;
        ContentCategory contentCategory_ = ContentCategory::All;
        std::array<char, 128> launcherProjectName_{};
        std::array<char, 512> launcherProjectLocation_{};
        std::array<char, 512> openProjectPath_{};
        std::array<char, 128> createShaderName_{};
        std::array<char, 128> createFolderName_{};
        std::array<char, 128> shaderSearch_{};
        std::filesystem::path recentProjectsFile_{};
        std::vector<std::filesystem::path> recentProjects_{};
        Neo::Core::Project currentProject_{};
        int selectedSceneNode_ = -1;
        int selectionPivotSceneNode_ = -1;
        int selectedContentItem_ = 0;
        std::array<char, 128> contentSearch_{};
        std::string contentFolder_{};
        bool staticMeshEditorOpen_ = false;
        std::string staticMeshEditorAssetPath_{};
        StaticMeshPreviewMode staticMeshPreviewMode_ = StaticMeshPreviewMode::Solid;
        CameraState staticMeshEditorCamera_{ { 0.0f, 1.5f, -6.0f }, 0.0f, 0.0f, 7.5f, 0.12f };
        bool staticMeshPreviewCameraActive_ = false;
        bool staticMeshEditorGizmoActive_ = false;
        POINT staticMeshPreviewCameraAnchorScreen_{};
        std::vector<std::pair<std::string, std::string>> visibleContentFolders_{};
        std::vector<std::pair<std::size_t, Neo::Core::AssetRecord>> visibleContentAssets_{};
        std::unordered_map<std::string, MeshCollisionSettings> meshCollisionSettings_{};
        std::unordered_map<std::string, StaticMeshPreviewData> staticMeshPreviewCache_{};
        std::vector<bool> selectedSceneNodes_{ false, false };
        std::vector<SceneNodeState> sceneNodes_{
            SceneNodeState{ SceneNodeKind::EditorCamera, "Editor Camera", TransformState{ { 0.0f, 2.5f, -8.0f }, { -2.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f } } },
            SceneNodeState{ SceneNodeKind::DynamicBox, "Cube", TransformState{ { 0.0f, 3.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f } } }
        };
        std::vector<EditorUndoState> undoStack_{};
        std::vector<StaticMeshEditorUndoState> staticMeshEditorUndoStack_{};
        std::uint64_t editorUndoSequence_ = 0;
        bool sceneEditTransactionActive_ = false;
        bool staticMeshEditorEditTransactionActive_ = false;
        bool createShaderPopupQueued_ = false;
        bool createFolderPopupQueued_ = false;
        bool textureCompressionActive_ = false;
        std::size_t textureCompressionCompleted_ = 0;
        std::size_t textureCompressionTotal_ = 0;
        std::string textureCompressionCurrent_{};
        std::string textureCompressionError_{};
        std::vector<std::filesystem::path> textureCompressionQueue_{};
        bool meshConversionActive_ = false;
        std::size_t meshConversionCompleted_ = 0;
        std::size_t meshConversionTotal_ = 0;
        std::string meshConversionCurrent_{};
        std::string meshConversionError_{};
        std::vector<std::filesystem::path> meshConversionQueue_{};
        std::vector<TransformState> playSessionTransformBackup_{};
        CameraState camera_{};
        Neo::Core::JobSystem engineJobSystem_{};
        Neo::Core::AssetDatabase assetDatabase_{ engineJobSystem_ };
        Neo::Core::FramePipeline framePipeline_{};
        Neo::Core::FrameArena frameArena_{ 2 * 1024 * 1024 };
        Dx12Renderer renderer_{};
        PhysicsWorld physics_{};
