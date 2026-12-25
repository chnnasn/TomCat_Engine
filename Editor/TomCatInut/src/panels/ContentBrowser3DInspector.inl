void ContentBrowserPanel::Draw3DAssetInspector(const std::filesystem::path& path,
    const AssetMetadata& metadata, bool writable)
{
    auto& assets=AssetManager::Get();
    const auto id=uint64_t(metadata.Handle);
    if (!id) return;
    constexpr const char* maps[]={"AlbedoMap","NormalMap","MetallicRoughnessMap","OcclusionMap","EmissiveMap"};
    const bool material=metadata.Type==AssetType::Material;
    if (m_Inspector3DHandle!=id || (!m_MaterialDirty && m_Inspector3DRevision!=assets.GetImportRevision())) {
        m_Inspector3DHandle=id;
        m_Inspector3DRevision=assets.GetImportRevision();
        m_InspectorModel.reset(); m_InspectorSurface.reset(); m_InspectorMaps={};
        m_PreviewTime=0; m_PreviewClip=0; m_PreviewPlaying=false; m_PreviewDirty=true; m_MaterialDirty=false;
        if (material) {
            MaterialCache cache;
            if (auto surface=cache.Resolve(metadata.Handle)) {
                m_InspectorSurface=CreateRef<PBRMaterial3D>(*surface);
                m_MaterialSource=m_InspectorSource;
                auto doc=assets.GetRuntimeMaterial(metadata.Handle);
                for (const auto& t:doc->Textures)
                    for (int i=0;i<5;++i) if(t.Name==maps[i]) m_InspectorMaps[i]=uint64_t(t.Texture);
            }
        } else {
            m_ModelImportScale = 1.0f;
            m_ModelImportFlipUVs = true;
            m_ModelImportAnimations = true;
            if (auto it = metadata.ImportSettings.find("modelScale"); it != metadata.ImportSettings.end())
                try {
                    const float parsed = std::stof(it->second);
                    if (std::isfinite(parsed)) m_ModelImportScale = std::clamp(parsed, 0.001f, 10000.0f);
                } catch (...) {}
            if (auto it = metadata.ImportSettings.find("flipUVs"); it != metadata.ImportSettings.end())
                m_ModelImportFlipUVs = (it->second != "false" && it->second != "0");
            if (auto it = metadata.ImportSettings.find("importAnimations"); it != metadata.ImportSettings.end())
                m_ModelImportAnimations = (it->second != "false" && it->second != "0");
            auto loaded=assets.LoadMesh(metadata.Handle);
            if (loaded.Succeeded()) m_InspectorModel=Model::FromArtifact(loaded.Asset);
        }
    }
    if (!m_InspectorModel && !m_InspectorSurface) return;
    if (material) {
        auto& m=*m_InspectorSurface;
        bool edit=false;
        ImGui::BeginDisabled(!writable);
        edit|=InspectorUI::Color("Base color",&m.BaseColor.x);
        edit|=InspectorUI::SliderFloat("Metallic",&m.Metallic,0,1,"%.3f",ImGuiSliderFlags_AlwaysClamp);
        edit|=InspectorUI::SliderFloat("Roughness",&m.Roughness,0,1,"%.3f",ImGuiSliderFlags_AlwaysClamp);
        edit|=InspectorUI::SliderFloat("Ambient occlusion",&m.AO,0,1,"%.3f",ImGuiSliderFlags_AlwaysClamp);
        edit|=InspectorUI::Color3("Emission",&m.Emission.x,ImGuiColorEditFlags_HDR|ImGuiColorEditFlags_Float);
        edit|=InspectorUI::DragFloat("Normal scale",&m.NormalScale,.01f,0,16,"%.3f",ImGuiSliderFlags_AlwaysClamp);
        edit|=InspectorUI::DragFloat4("UV scale / offset",&m.UVScaleOffset.x,.01f);
        if (!m.CustomShader) {
            int shading=int(m.Shading);
            if (InspectorUI::Combo("Shading model",&shading,"PBR\0Toon (Cel)\0Unlit\0")) {
                m.Shading=ShadingModel3D(shading); edit=true;
            }
            if (shading==1) edit|=InspectorUI::SliderInt("Toon steps",&m.ToonSteps,2,8,"%d",ImGuiSliderFlags_AlwaysClamp);
            edit|=InspectorUI::Color3("Rim color",&m.RimColor.x,ImGuiColorEditFlags_HDR|ImGuiColorEditFlags_Float);
            edit|=InspectorUI::SliderFloat("Rim power",&m.RimPower,0.25f,12.0f,"%.2f",ImGuiSliderFlags_AlwaysClamp);
        }
        int mode=int(m.Mode);
        if (InspectorUI::Combo("Render mode",&mode,"Opaque\0Alpha Cutout\0Transparent\0")) {
            m.Mode=RenderMode3D(mode); edit=true;
        }
        if(mode==1) edit|=InspectorUI::SliderFloat("Alpha cutoff",&m.AlphaCutoff,0,1,"%.3f",ImGuiSliderFlags_AlwaysClamp);
        edit|=InspectorUI::Checkbox("Double sided",&m.DoubleSided);
        edit|=InspectorUI::Checkbox("Additive blend",&m.Additive);
        Ref<Texture2D>* textures[]={&m.Albedo,&m.Normal,&m.MetallicRoughness,&m.Occlusion,&m.Emissive};
        for(int i=0;i<5;++i) {
            ImGui::PushID(maps[i]);
            const auto* texture=assets.GetRegistry().GetMetadata(AssetHandle(m_InspectorMaps[i]));
            const auto label=std::string(maps[i])+"  "+(texture?PathToUTF8(texture->FilePath.filename()):"None");
            ImGui::Button(label.c_str());
            if(ImGui::BeginDragDropTarget()) {
                if(const auto* payload=ImGui::AcceptDragDropPayload(AssetDragDropPayloadID);
                    payload && payload->DataSize==sizeof(uint64_t)) {
                    uint64_t handle; std::memcpy(&handle,payload->Data,sizeof(handle));
                    const auto* dropped=assets.GetRegistry().GetMetadata(AssetHandle(handle));
                    if(dropped && dropped->Type==AssetType::Texture2D) {
                        m_InspectorMaps[i]=handle;
                        *textures[i]=assets.LoadTexture(AssetHandle(handle));
                        if (textures[i] == &m.Emissive && m.Emission == glm::vec3(0))
                            m.Emission = glm::vec3(1);
                        edit=true;
                    }
                }
                ImGui::EndDragDropTarget();
            }
            if(m_InspectorMaps[i]) {
                ImGui::SameLine();
                if(ImGui::SmallButton("Clear")) {m_InspectorMaps[i]=0; textures[i]->reset(); edit=true;}
            }
            ImGui::PopID();
        }
        m_MaterialDirty|=edit; m_PreviewDirty|=edit;
        ImGui::BeginDisabled(!m_MaterialDirty);
        if (DocumentCommands::Button("Save material")) {
            std::vector<uint8_t> current,artifact;
            std::string error;
            if (ReadInspectorBytes(path,current,error,4*1024*1024) &&
                std::string(current.begin(),current.end())==m_MaterialSource) {
                try {
                    auto root=YAML::Load(m_MaterialSource);
                    auto set=[&](const char* key,const char* type,const auto& value) {
                        auto p=root["Parameters"][key];p["Type"]=type;p["Value"]=value;
                    };
                    auto vector=[](glm::vec4 v){return std::vector<float>{v.x,v.y,v.z,v.w};};
                    m.Metallic = std::clamp(m.Metallic, 0.0f, 1.0f);
                    m.Roughness = std::clamp(m.Roughness, 0.0f, 1.0f);
                    m.AO = std::clamp(m.AO, 0.0f, 1.0f);
                    m.AlphaCutoff = std::clamp(m.AlphaCutoff, 0.0f, 1.0f);
                    m.NormalScale = std::max(0.0f, m.NormalScale);
                    m.ToonSteps = std::clamp(m.ToonSteps, 2, 8);
                    m.RimPower = std::max(0.1f, m.RimPower);
                    if (!m.CustomShader && root["Shader"] && root["Shader"].IsScalar()) {
                        const std::string curShader = root["Shader"].Scalar();
                        if (curShader == "BuiltinPBR3D" || curShader == "BuiltinToon3D" || curShader == "BuiltinUnlit3D") {
                            root["Shader"] = m.Shading == ShadingModel3D::Toon ? "BuiltinToon3D"
                                : m.Shading == ShadingModel3D::Unlit ? "BuiltinUnlit3D" : "BuiltinPBR3D";
                        }
                    }
                    set("BaseColor","Float4",vector(m.BaseColor)); set("Emission","Float4",vector(glm::vec4(m.Emission,1)));
                    set("UVScaleOffset","Float4",vector(m.UVScaleOffset)); set("Metallic","Float",m.Metallic);
                    set("Roughness","Float",m.Roughness); set("AO","Float",m.AO);
                    set("DoubleSided","Bool",m.DoubleSided);set("RenderMode","Int",int(m.Mode));
                    set("AlphaCutoff","Float",m.AlphaCutoff);set("NormalScale","Float",m.NormalScale);
                    set("Additive","Bool",m.Additive);
                    if (!m.CustomShader) {
                        set("ShadingModel","Int",int(m.Shading));set("ToonSteps","Int",m.ToonSteps);
                        set("RimColor","Float3",std::vector<float>{m.RimColor.x,m.RimColor.y,m.RimColor.z});
                        set("RimPower","Float",m.RimPower);
                    }
                    for(int i=0;i<5;++i) root["Textures"][maps[i]]=m_InspectorMaps[i];
                    auto source=YAML::Dump(root);
                    std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(source.data()),source.size());
                    if(BuildMaterialArtifact(bytes,artifact,error) && FileSystem::WriteFileAtomically(path,source,error)) {
                        m_MaterialSource=source; m_MaterialDirty=false; assets.ImportAsset(metadata.FilePath);
                        RefreshInspectorDetails(path,AssetType::Material,false);
                    }
                } catch(const YAML::Exception& ex) {error=ex.what();}
            } else if(error.empty()) error="Material changed on disk. Reload the source to discard this draft.";
            m_InspectorReadError=error;
        }
        ImGui::SameLine();
        if(ImGui::Button("Reload source")) {m_MaterialDirty=false;m_Inspector3DHandle=0;RefreshInspectorDetails(path,metadata.Type,false);}
        ImGui::EndDisabled();ImGui::EndDisabled();
    } else {
        if (ImGui::CollapsingHeader("Model Import Settings", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::BeginDisabled(!writable);
            InspectorUI::DragFloat("Scale Factor", &m_ModelImportScale, 0.01f, 0.001f, 10000.0f, "%.4f", ImGuiSliderFlags_AlwaysClamp);
            InspectorUI::Checkbox("Flip UVs", &m_ModelImportFlipUVs);
            InspectorUI::Checkbox("Import Animations", &m_ModelImportAnimations);
            if (ImGui::Button("Apply & Reimport")) {
                const float clampedScale = std::isfinite(m_ModelImportScale) ? std::clamp(m_ModelImportScale, 0.001f, 10000.0f) : 1.0f;
                m_ModelImportScale = clampedScale;
                AssetImportSettings next = metadata.ImportSettings;
                if (std::abs(clampedScale - 1.0f) > 1e-5f) {
                    std::ostringstream ss; ss.imbue(std::locale::classic()); ss << clampedScale;
                    next["modelScale"] = ss.str();
                } else next.erase("modelScale");
                if (!m_ModelImportFlipUVs) next["flipUVs"] = "false";
                else next.erase("flipUVs");
                if (!m_ModelImportAnimations) next["importAnimations"] = "false";
                else next.erase("importAnimations");
                if (!assets.SetImportSettings(metadata.Handle, next))
                    m_InspectorReadError = "Could not apply model import settings.";
                else
                    m_InspectorReadError.clear();
            }
            ImGui::SameLine();
            if (ImGui::Button("Extract Materials (.tcmat)")) {
                const auto& submeshes = m_InspectorModel->GetSubmeshes();
                const std::string stemUtf8 = PathToUTF8(path.stem());
                auto finiteOr = [](float v, float fallback) { return std::isfinite(v) ? v : fallback; };
                std::string extractError;
                for (size_t i = 0; i < submeshes.size(); ++i) {
                    const auto& sub = submeshes[i];
                    const glm::vec4 c = sub.Material ? sub.Material->BaseColor : sub.DiffuseColor;
                    const float metallic = std::clamp(finiteOr(sub.Material ? sub.Material->Metallic : 0.0f, 0.0f), 0.0f, 1.0f);
                    const float roughness = std::clamp(finiteOr(sub.Material ? sub.Material->Roughness : 0.5f, 0.5f), 0.0f, 1.0f);
                    const float ao = std::clamp(finiteOr(sub.Material ? sub.Material->AO : 1.0f, 1.0f), 0.0f, 1.0f);
                    const glm::vec3 em = sub.Material ? sub.Material->Emission : glm::vec3(0.0f);
                    const int mode = sub.Material ? std::clamp(int(sub.Material->Mode), 0, 2) : 0;
                    const bool dbl = sub.Material ? sub.Material->DoubleSided : false;
                    std::ostringstream matYaml;
                    matYaml.imbue(std::locale::classic());
                    matYaml << "SchemaVersion: 1\nShader: BuiltinPBR3D\nParameters:\n"
                        << "  BaseColor: {Type: Float4, Value: [" << finiteOr(c.r, 1.f) << ", " << finiteOr(c.g, 1.f) << ", " << finiteOr(c.b, 1.f) << ", " << finiteOr(c.a, 1.f) << "]}\n"
                        << "  Metallic: {Type: Float, Value: " << metallic << "}\n"
                        << "  Roughness: {Type: Float, Value: " << roughness << "}\n"
                        << "  AO: {Type: Float, Value: " << ao << "}\n"
                        << "  Emission: {Type: Float4, Value: [" << finiteOr(em.r, 0.f) << ", " << finiteOr(em.g, 0.f) << ", " << finiteOr(em.b, 0.f) << ", 1]}\n"
                        << "  RenderMode: {Type: Int, Value: " << mode << "}\n"
                        << "  DoubleSided: {Type: Bool, Value: " << (dbl ? "true" : "false") << "}\n";
                    std::filesystem::path matPath = path.parent_path() / UTF8ToPath(stemUtf8 + "_Mat_" + std::to_string(i) + ".tcmat");
                    std::error_code ec;
                    bool pathAvailable = !std::filesystem::exists(matPath, ec) && !ec;
                    for (int suffix = 1; !pathAvailable && !ec && suffix < 1000; ++suffix) {
                        matPath = path.parent_path() / UTF8ToPath(stemUtf8 + "_Mat_" + std::to_string(i) + "_" + std::to_string(suffix) + ".tcmat");
                        pathAvailable = !std::filesystem::exists(matPath, ec) && !ec;
                    }
                    if (!pathAvailable) {
                        if (extractError.empty())
                            extractError = ec ? ("Could not inspect destination path: " + ec.message())
                                : "Could not find a unique material filename (limit reached).";
                        continue;
                    }
                    std::string err;
                    if (FileSystem::WriteFileAtomically(matPath, matYaml.str(), err)) {
                        const auto assetPath = metadata.FilePath.parent_path() / matPath.filename();
                        if (!uint64_t(assets.ImportAsset(assetPath)) && extractError.empty())
                            extractError = "Material written, but asset import failed for " + PathToUTF8(matPath.filename());
                    } else if (extractError.empty()) {
                        extractError = err;
                    }
                }
                m_InspectorReadError = extractError;
            }
            ImGui::EndDisabled();
        }
        const auto& parts=m_InspectorModel->GetSubmeshes();
        if(ImGui::TreeNode("Submeshes and LODs")) {
            for(size_t i=0;i<parts.size();++i) if(parts[i].Mesh) {
                ImGui::Text("Submesh %zu",i);
                for(unsigned lod=0;lod<parts[i].Mesh->GetLodCount();++lod)
                    ImGui::BulletText("LOD %u: %u triangles",lod,parts[i].Mesh->GetIndexCount(lod)/3);
            }
            ImGui::TreePop();
        }
        const auto& rig=m_InspectorModel->GetSkeleton();
        if(!rig.Bones.empty() && ImGui::TreeNode("Skeleton")) {
            for(const auto& bone:rig.Bones) {
                int depth=0;
                for(int parent=bone.Parent;parent>=0;parent=rig.Bones[parent].Parent) ++depth;
                ImGui::Text("%*s%s",depth*2,"",bone.Name.c_str());
            }
            ImGui::TreePop();
        }
        if(!rig.Clips.empty()) {
            if(InspectorUI::BeginCombo("Clip",rig.Clips[m_PreviewClip].Name.c_str())) {
                for(int i=0;i<int(rig.Clips.size());++i)
                    if(ImGui::Selectable(rig.Clips[i].Name.c_str(),i==m_PreviewClip)) {m_PreviewClip=i;m_PreviewTime=0;m_PreviewDirty=true;}
                ImGui::EndCombo();
            }
            if(ImGui::Button(m_PreviewPlaying?"Pause":"Play")) m_PreviewPlaying=!m_PreviewPlaying;
            const float duration=rig.Clips[m_PreviewClip].Duration;
            m_PreviewDirty|=InspectorUI::SliderFloat("Time (s)",&m_PreviewTime,0,duration);
            if(m_PreviewPlaying && duration>0) {m_PreviewTime=std::fmod(m_PreviewTime+ImGui::GetIO().DeltaTime,duration);m_PreviewDirty=true;}
        }
    }
    if (!ImGui::CollapsingHeader("3D preview",ImGuiTreeNodeFlags_DefaultOpen)) return;
    if (!m_Inspector3DTarget) {
        FramebufferSpecification spec;spec.Width=256;spec.Height=256;
        spec.Attachments={FramebufferTextureFormat::RGBA8,FramebufferTextureFormat::RED_INTEGER,FramebufferTextureFormat::Depth};
        m_Inspector3DTarget=Framebuffer::Create(spec);
    }
    if (m_PreviewDirty) {
        auto state=RenderCommand::CaptureState();
        m_Inspector3DTarget->Bind();
        RenderCommand::SetClearColor({.15f,.15f,.16f,1});RenderCommand::Clear();
        glm::vec3 low(-.55f),high(.55f);
        if(m_InspectorModel) m_InspectorModel->GetBounds(low,high);
        auto center=.5f*(low+high);
        const float radius=std::max(.01f,.5f*glm::length(high-low));
        RenderCameraView view; view.Position=center+glm::normalize(glm::vec3(1,.65f,2))*radius*2.9f;
        view.ViewProjection=glm::perspective(glm::radians(45.f),1.f,radius*.01f,radius*10.f)*
            glm::lookAt(view.Position,center,glm::vec3(0,1,0));
        Renderer3D::BeginScene(view);
        Renderer3D::Light key; key.Direction={-.4f,-.7f,-1}; key.CastShadows=false;
        Renderer3D::SetLighting({key},{});
        Renderer3D::Surface surface;surface.CastShadows=false;surface.ReceiveShadows=false;
        if(m_InspectorModel) {
            const auto& rig=m_InspectorModel->GetSkeleton();
            if(!rig.Bones.empty()) {
                std::vector<BonePose> pose;std::vector<glm::mat4> globals;
                surface.Skin=CreateRef<std::vector<glm::mat4>>();
                rig.Sample(rig.Clips.empty()?-1:m_PreviewClip,m_PreviewTime,pose);rig.Matrices(pose,globals,*surface.Skin);
            }
            Renderer3D::SetSurface(surface); Renderer3D::DrawModel(m_InspectorModel,glm::mat4(1));
        } else {
            surface.Material=m_InspectorSurface;Renderer3D::SetSurface(surface);
            Renderer3D::DrawMesh(Mesh::GetSharedPrimitive(MeshPrimitive::Sphere),glm::mat4(1),{},glm::vec4(1),false);
        }
        Renderer3D::EndScene();m_Inspector3DTarget->Unbind();m_PreviewDirty=false;
    }
    float size=std::min(256.f,ImGui::GetContentRegionAvail().x);
    ImGui::Image(reinterpret_cast<ImTextureID>(m_Inspector3DTarget->GetColorAttachmentUITextureID()),{size,size},{0,1},{1,0});
}
