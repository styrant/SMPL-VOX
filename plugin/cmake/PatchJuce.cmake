# Adds HostProvidedContextMenu::addPluginItem to JUCE: the plugin appends its own items (e.g. "Type value")
# to the host's native VST3 parameter menu (IContextMenu::addItem), so right-click shows the host's own menu
# with both host and plugin entries. Idempotent; runs at configure time.
function(smpl_patch_juce juce_root)
    set(h "${juce_root}/modules/juce_audio_processors/processors/juce_AudioProcessorEditorHostContext.h")
    set(c "${juce_root}/modules/juce_audio_plugin_client/juce_audio_plugin_client_VST3.cpp")

    file(READ "${h}" H)
    string(FIND "${H}" "addPluginItem" done)
    if(done EQUAL -1)
        set(a [==[    virtual void showNativeMenu (Point<int> pos) const = 0;
]==])
        set(b [==[
    /** SMPL patch: append a plugin item to the host's native menu (VST3 only; elsewhere a no-op).
        The action runs on the message thread after the host's menu has closed.
    */
    virtual void addPluginItem (const String& name, std::function<void()> action) { ignoreUnused (name, action); }
]==])
        string(FIND "${H}" "${a}" p)
        if(p EQUAL -1)
            message(FATAL_ERROR "PatchJuce: anchor not found in ${h}")
        endif()
        string(REPLACE "${a}" "${a}${b}" H "${H}")
        file(WRITE "${h}" "${H}")
        message(STATUS "PatchJuce: patched HostProvidedContextMenu")
    endif()

    file(READ "${c}" C)
    string(FIND "${C}" "addPluginItem" done)
    if(done EQUAL -1)
        set(a1 [==[            contextMenu->popup (scaled.x, scaled.y);
        }
]==])
        set(b1 [==[
        void addPluginItem (const String& name, std::function<void()> action) override
        {
            struct Target final : public Vst::IContextMenuTarget
            {
                explicit Target (std::function<void()> f) : fn (std::move (f)) {}
                JUCE_DECLARE_VST3_COM_REF_METHODS
                tresult PLUGIN_API queryInterface (const ::Steinberg::TUID targetIID, void** obj) override
                {
                    return testForMultiple (*this, targetIID, UniqueBase<Vst::IContextMenuTarget>{}, UniqueBase<FUnknown>{}).extract (obj);
                }
                tresult PLUGIN_API executeMenuItem (int32) override
                {
                    if (fn) { auto f = fn; MessageManager::callAsync ([f] { f(); }); }
                    return kResultOk;
                }
                std::function<void()> fn;
                std::atomic<int> refCount { 1 };
            };

            if (pluginTargets.empty() && contextMenu->getItemCount() > 0)
            {
                Vst::IContextMenuItem sep {};
                sep.tag = 0x534d0000;
                sep.flags = Vst::IContextMenuItem::kIsSeparator;
                VSTComSmartPtr<Vst::IContextMenuTarget> none { new Target ({}), IncrementRef::no };
                contextMenu->addItem (sep, none.get());
                pluginTargets.push_back (none);
            }
            Vst::IContextMenuItem item {};
            toString128 (item.name, name);
            item.tag = (int32) (0x534d0001 + (int) pluginTargets.size());
            VSTComSmartPtr<Vst::IContextMenuTarget> t { new Target (std::move (action)), IncrementRef::no };
            contextMenu->addItem (item, t.get());
            pluginTargets.push_back (t);
        }
]==])
        set(a2 [==[        VSTComSmartPtr<Vst::IContextMenu> contextMenu;
]==])
        set(b2 [==[        std::vector<VSTComSmartPtr<Vst::IContextMenuTarget>> pluginTargets;   // SMPL patch
]==])
        foreach(x a1 a2)
            string(FIND "${C}" "${${x}}" p)
            if(p EQUAL -1)
                message(FATAL_ERROR "PatchJuce: anchor ${x} not found in ${c}")
            endif()
        endforeach()
        string(REPLACE "${a1}" "${a1}${b1}" C "${C}")
        string(REPLACE "${a2}" "${a2}${b2}" C "${C}")
        file(WRITE "${c}" "${C}")
        message(STATUS "PatchJuce: patched VST3 EditorContextMenu")
    endif()
endfunction()
