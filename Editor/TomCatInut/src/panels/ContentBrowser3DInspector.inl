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
            auto loaded=assets.LoadMesh(metadata.Handle);
            if (loaded.Succeeded()) m_InspectorModel=Model::FromArtifact(loaded.Asset);
        }
    }
    if (!m_InspectorModel && !m_InspectorSurface) return;
    if (material) {
        auto& m=*m_InspectorSurface;
        bool edit=false;
        ImGui::BeginDisabled(!writable);
        edit|=ImGui::ColorEdit4("Base color",&m.BaseColor.x);
        edit|=ImGui::SliderFloat("Metallic",&m.Metallic,0,1);
        edit|=ImGui::SliderFloat("Roughness",&m.Roughness,0,1);
        edit|=ImGui::SliderFloat("Ambient occlusion",&m.AO,0,1);
        edit|=ImGui::ColorEdit3("Emission",&m.Emission.x,ImGuiColorEditFlags_HDR|ImGuiColorEditFlags_Float);
        edit|=ImGui::DragFloat("Normal scale",&m.NormalScale,.01f,0,16);
        edit|=ImGui::DragFloat4("UV scale / offset",&m.UVScaleOffset.x,.01f);
        int mode=int(m.Mode);
        if (ImGui::Combo("Render mode",&mode,"Opaque\0Alpha Cutout\0Transparent\0")) {
            m.Mode=RenderMode3D(mode); edit=true;
        }
        if(mode==1) edit|=ImGui::SliderFloat("Alpha cutoff",&m.AlphaCutoff,0,1);
        edit|=ImGui::Checkbox("Double sided",&m.DoubleSided);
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
        if (ImGui::Button("Save material")) {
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
                    set("BaseColor","Float4",vector(m.BaseColor)); set("Emission","Float4",vector(glm::vec4(m.Emission,1)));
                    set("UVScaleOffset","Float4",vector(m.UVScaleOffset)); set("Metallic","Float",m.Metallic);
                    set("Roughness","Float",m.Roughness); set("AO","Float",m.AO);
                    set("DoubleSided","Bool",m.DoubleSided);set("RenderMode","Int",int(m.Mode));
                    set("AlphaCutoff","Float",m.AlphaCutoff);set("NormalScale","Float",m.NormalScale);
                    for(int i=0;i<5;++i) root["Textures"][maps[i]]=m_InspectorMaps[i];
                    auto source=YAML::Dump(root);
                    std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(source.data()),source.size());
                    if(BuildMaterialArtifact(bytes,artifact,error) && FileSystem::WriteFileAtomically(path,source,error)) {
                        m_MaterialSource=source; m_MaterialDirty=false; assets.ImportAsset(path);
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
            if(ImGui::BeginCombo("Clip",rig.Clips[m_PreviewClip].Name.c_str())) {
                for(int i=0;i<int(rig.Clips.size());++i)
                    if(ImGui::Selectable(rig.Clips[i].Name.c_str(),i==m_PreviewClip)) {m_PreviewClip=i;m_PreviewTime=0;m_PreviewDirty=true;}
                ImGui::EndCombo();
            }
            if(ImGui::Button(m_PreviewPlaying?"Pause":"Play")) m_PreviewPlaying=!m_PreviewPlaying;
            const float duration=rig.Clips[m_PreviewClip].Duration;
            m_PreviewDirty|=ImGui::SliderFloat("Time (s)",&m_PreviewTime,0,duration);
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
