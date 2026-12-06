#include "pch.h"

#include "DialogueCameraTrace.h"

#include "DevToolsService.h"
#include "GameIDs.h"

#include "fusionframework/Paths.h"

#include <cmath>
#include <cstddef>
#include <ctime>

namespace fusiontools {
    namespace {
        // Rows from just before the dialogue camera starts and just after it ends.
        constexpr double kRollSeconds = 1.0;
        // Menu and topic events are rarer and usually fire before the camera starts, so they wait longer.
        constexpr double kEventPrerollSeconds = 5.0;

        // DialogueCameraState's own members after ThirdPersonState, from the 1.10.155 PDB.
        // DialogueCameraState::Update reads them at these offsets on 1.10.163 and 1.11.240.
        struct DialogueCameraData {
            float              cameraTimer;                // 138
            float              cameraMinTimer;             // 13C
            void*              cameraList;                 // 140
            RE::BGSCameraShot* shot;                       // 148
            RE::BGSCameraShot* lastShots[4];               // 150
            void*              imagespaceMod;              // 170
            RE::Actor*         player;                     // 178
            RE::TESObjectREFR* target;                     // 180
            RE::TESObjectREFR* speaker;                    // 188
            RE::TESObjectREFR* listener;                   // 190
            RE::TESObjectREFR* primary;                    // 198
            RE::TESObjectREFR* eventCamRef;                // 1A0
            RE::TESObjectREFR* eventCamTargetRef;          // 1A8
            RE::NiNode*        midLookAt;                  // 1B0
            RE::NiNode*        midGround;                  // 1B8
            float              playbackTimer;              // 1C0
            float              nextSceneTimer;             // 1C4
            RE::BGSCameraPath* path;                       // 1C8
            std::int32_t       action;                     // 1D0
            std::int32_t       newAction;                  // 1D4
            float              pathMaxTime;                // 1D8
            RE::BGSCameraPath* forcePath;                  // 1E0
            std::int32_t       zoom;                       // 1E8
            std::uint32_t      shootActionsAvailable;      // 1EC
            std::uint32_t      shootActionsPlayed;         // 1F0
            RE::NiPoint3       rotation;                   // 1F4
            RE::NiPoint3       translation;                // 200
            RE::NiPoint3       playerStartingPos;          // 20C
            bool               controlsReenabled;          // 218
            bool               playOpening;                // 219
            bool               changedSpeakerAndListener;  // 21A
            bool               enteredFrom1stP;            // 21B
            bool               allow1stP;                  // 21C
            bool               playingEventCam;            // 21D
        };
        static_assert(sizeof(RE::ThirdPersonState) == 0x138);
        static_assert(offsetof(DialogueCameraData, shot) == 0x148 - 0x138);
        static_assert(offsetof(DialogueCameraData, target) == 0x180 - 0x138);
        static_assert(offsetof(DialogueCameraData, playbackTimer) == 0x1C0 - 0x138);
        static_assert(offsetof(DialogueCameraData, path) == 0x1C8 - 0x138);
        static_assert(offsetof(DialogueCameraData, zoom) == 0x1E8 - 0x138);
        static_assert(offsetof(DialogueCameraData, translation) == 0x200 - 0x138);
        static_assert(offsetof(DialogueCameraData, playingEventCam) == 0x21D - 0x138);

        struct Spring {
            RE::NiPoint3 position;
            RE::NiPoint3 velocity;
            float        constant;
        };
        static_assert(sizeof(Spring) == 0x1C);

        // BGSCameraShotContext from the 1.10.155 PDB. The node, spring, yaw/pitch and offset reads match
        // BGSCameraShot::Update/GetTargetPos on 1.10.163 and 1.11.240.
        struct CameraShotContext {
            Spring              locationSpring;           // 000
            Spring              locationRadiusSpring;     // 01C
            float               locationPitchSpring[3];   // 038
            Spring              targetSpring;             // 044
            Spring              targetOffscreenSpring;    // 060
            Spring              targetRefrPosSpring;      // 07C
            Spring              rotationOffsetSpring;     // 098
            std::byte           pad0B4[0xC];              // 0B4
            float               refrRelativeLocation[4];  // 0C0
            RE::NiAVObject*     locationNode;             // 0D0
            RE::NiAVObject*     prevLocationNode;         // 0D8
            RE::NiAVObject*     targetNode;               // 0E0
            RE::NiAVObject*     prevTargetNode;           // 0E8
            RE::ObjectRefHandle attackerRef;              // 0F0
            RE::ObjectRefHandle targetRef;                // 0F4
            RE::NiNode*         cameraNode;               // 0F8
            RE::NiAVObject*     imagespaceTarget;         // 100
            void*               cameraHandle;             // 108
            void*               prevCameraModel;          // 110
            std::int32_t        camUser;                  // 118
            float               targetOffscreenBorder;    // 11C
            float               cameraPosPitch;           // 120
            float               cameraPosYaw;             // 124
            std::int8_t         cameraHasRotation;        // 128
            bool                resetSprings;             // 129
            bool                referenceRelative;        // 12A
            bool                synchronizedAnimActive;   // 12B
            bool                enableFOVChange;          // 12C
            RE::NiPoint3        currentCameraPos;         // 130
        };
        static_assert(offsetof(CameraShotContext, targetSpring) == 0x44);
        static_assert(offsetof(CameraShotContext, rotationOffsetSpring) == 0x98);
        static_assert(offsetof(CameraShotContext, locationNode) == 0xD0);
        static_assert(offsetof(CameraShotContext, targetNode) == 0xE0);
        static_assert(offsetof(CameraShotContext, attackerRef) == 0xF0);
        static_assert(offsetof(CameraShotContext, camUser) == 0x118);
        static_assert(offsetof(CameraShotContext, cameraPosYaw) == 0x124);
        static_assert(offsetof(CameraShotContext, currentCameraPos) == 0x130);

        const CameraShotContext* ShotContext()
        {
            static REL::Relocation<const CameraShotContext**> context{ ids::BGSCameraShot::Context };
            return *context.get();
        }

        float ForceResponseTimer()
        {
            static REL::Relocation<const float*> timer{ ids::DialogueCameraState::PlayerForceResponseDelayTimer };
            return *timer.get();
        }

        float SkipShortLineTime()
        {
            static REL::Relocation<const float*> timer{ ids::DialogueCameraState::SkipShortLineCameraTime };
            return *timer.get();
        }

        const void* CurrentResponse()
        {
            static REL::Relocation<const void* const*> response{ ids::DialogueCameraState::CurrentResponse };
            return *response.get();
        }

        RE::BSFaceGenAnimationData* FaceData(RE::Actor& a_actor)
        {
            static REL::Relocation<RE::BSFaceGenAnimationData* (*)(RE::AIProcess*, RE::Actor*)> func{ ids::AIProcess::GetFaceAnimationData };
            return a_actor.currentProcess ? func(a_actor.currentProcess, std::addressof(a_actor)) : nullptr;
        }

        std::uint32_t FormID(const RE::TESForm* a_form)
        {
            return a_form ? a_form->GetFormID() : 0;
        }

        std::uint32_t HeadTrackTarget(RE::Actor& a_actor)
        {
            static REL::Relocation<RE::ObjectRefHandle* (*)(RE::AIProcess*, RE::ObjectRefHandle*)> func{ ids::AIProcess::GetCurrentHeadTrackTarget };
            if (!a_actor.currentProcess) {
                return 0;
            }
            RE::ObjectRefHandle handle;
            func(a_actor.currentProcess, std::addressof(handle));
            return FormID(handle.get().get());
        }

        RE::NiAVObject* HeadNode(RE::Actor& a_actor)
        {
            static const RE::BSFixedString head{ "HEAD" };
            auto* root = a_actor.Get3D(false);
            return root ? root->GetObjectByName(head) : nullptr;
        }

        std::string_view NodeName(const RE::NiAVObject* a_node)
        {
            return a_node ? std::string_view{ a_node->name.c_str() } : std::string_view{};
        }

        void AppendField(std::string& a_out, std::string_view a_value)
        {
            if (a_value.find_first_of(",\"\r\n") == std::string_view::npos) {
                a_out += a_value;
                return;
            }
            a_out += '"';
            for (const char c : a_value) {
                if (c == '"') {
                    a_out += '"';
                }
                a_out += c == '\r' || c == '\n' ? ' ' : c;
            }
            a_out += '"';
        }

        // Writes either the header or one row; Columns() calls it in the same order for both.
        class Csv {
        public:
            explicit Csv(bool a_header) : header_(a_header) {}

            void Prefix(std::string_view a_prefix) { prefix_ = a_prefix; }

            void Num(std::string_view a_name, float a_value, bool a_valid = true)
            {
                if (Next(a_name) && a_valid && std::isfinite(a_value)) {
                    std::format_to(std::back_inserter(line_), "{:.4f}", a_value);
                }
            }

            void Int(std::string_view a_name, std::int64_t a_value)
            {
                if (Next(a_name)) {
                    std::format_to(std::back_inserter(line_), "{}", a_value);
                }
            }

            void Id(std::string_view a_name, std::uint32_t a_formID)
            {
                if (Next(a_name)) {
                    std::format_to(std::back_inserter(line_), "{:08X}", a_formID);
                }
            }

            void Text(std::string_view a_name, std::string_view a_value)
            {
                if (Next(a_name)) {
                    AppendField(line_, a_value);
                }
            }

            void Vec(std::string_view a_name, const RE::NiPoint3& a_value, bool a_valid = true)
            {
                Num(a_name, a_value.x, a_valid, 'x');
                Num(a_name, a_value.y, a_valid, 'y');
                Num(a_name, a_value.z, a_valid, 'z');
            }

            [[nodiscard]] const std::string& Line() const { return line_; }

        private:
            void Num(std::string_view a_name, float a_value, bool a_valid, char a_axis)
            {
                if (Next(a_name, a_axis) && a_valid && std::isfinite(a_value)) {
                    std::format_to(std::back_inserter(line_), "{:.4f}", a_value);
                }
            }

            // False in header mode, where only the column name is written.
            bool Next(std::string_view a_name, char a_axis = '\0')
            {
                if (written_) {
                    line_ += ',';
                }
                written_ = true;
                if (!header_) {
                    return true;
                }
                line_ += prefix_;
                line_ += a_name;
                if (a_axis) {
                    line_ += a_axis;
                }
                return false;
            }

            std::string      line_;
            std::string_view prefix_;
            bool             header_;
            bool             written_{ false };
        };

        RE::Actor* DialogueNpc(const RE::MenuTopicManager* a_topics, const DialogueCameraData& a_data, const RE::Actor* a_player)
        {
            const auto menuSpeaker = a_topics ? a_topics->speaker.get() : RE::NiPointer<RE::TESObjectREFR>{};
            for (auto* ref : { menuSpeaker.get(), a_data.speaker, a_data.listener, a_data.target, a_data.primary }) {
                auto* actor = ref ? ref->As<RE::Actor>() : nullptr;
                if (actor && actor != a_player) {
                    return actor;
                }
            }
            return nullptr;
        }

        void ActorColumns(Csv& a_csv, std::string_view a_prefix, RE::Actor* a_actor, std::vector<std::uint32_t>& a_ids)
        {
            constexpr RE::NiPoint3 zero{};
            a_csv.Prefix(a_prefix);
            const bool has = a_actor != nullptr;
            a_csv.Id("id", FormID(a_actor));
            a_csv.Vec("", has ? RE::NiPoint3{ a_actor->data.location.x, a_actor->data.location.y, a_actor->data.location.z } : zero, has);
            a_csv.Num("h", has ? a_actor->data.angle.z : 0.0F, has);

            auto* head = has ? HeadNode(*a_actor) : nullptr;
            const auto& headRotate = head ? head->world.rotate : RE::NiMatrix3{};
            a_csv.Vec("head", head ? head->world.translate : zero, head != nullptr);
            // Two axes are enough to rebuild the bone's rotation for angular velocity.
            a_csv.Vec("hxa", headRotate * RE::NiPoint3{ 1.0F, 0.0F, 0.0F }, head != nullptr);
            a_csv.Vec("hya", headRotate * RE::NiPoint3{ 0.0F, 1.0F, 0.0F }, head != nullptr);

            auto* process = has ? a_actor->currentProcess : nullptr;
            auto* package = process ? process->currentPackage.package : nullptr;
            a_csv.Id("pkg", FormID(package));
            auto* scene = has ? a_actor->GetCurrentScene() : nullptr;
            a_csv.Id("scene", FormID(scene));
            a_csv.Int("phase", scene ? static_cast<std::int32_t>(scene->currentActivePhase) : -1);
            a_csv.Id("ht", has ? HeadTrackTarget(*a_actor) : 0);
            auto* face = has ? FaceData(*a_actor) : nullptr;
            a_csv.Int("lip", face ? static_cast<std::int64_t>(face->lipSyncState) : -1);
            a_csv.Num("vt", has ? a_actor->voiceTimer : 0.0F, has);
            a_csv.Num("vl", has ? a_actor->voiceLengthTotal : 0.0F, has);
            a_csv.Text("arch", face ? std::string_view{ face->faceAnimArchetype.c_str() } : std::string_view{});
            a_csv.Prefix("");

            for (const auto id : { FormID(a_actor), FormID(package), FormID(scene) }) {
                a_ids.push_back(id);
            }
        }

        struct Statics {
            float         forceResponseTimer;
            float         skipShortLineTime;
            std::uint32_t responseSeq;
        };

        void Columns(Csv& a_csv, RE::PlayerCamera& a_camera, const Statics& a_statics, std::vector<std::uint32_t>& a_ids)
        {
            constexpr RE::NiPoint3 zero{};
            const auto* state = a_camera.currentState.get();
            const auto* dialogueState = a_camera.cameraStates[RE::CameraState::kDialogue].get();
            const auto* topics = RE::MenuTopicManager::GetSingleton();
            a_csv.Int("state", state ? static_cast<std::int64_t>(state->id.underlying()) : -1);
            a_csv.Int("dlg_cam", state && state == dialogueState);
            a_csv.Int("menu", topics && topics->menuOpen);
            a_csv.Id("menu_spk", topics ? FormID(topics->speaker.get().get()) : 0);
            a_csv.Int("menu_input", topics && topics->allowInput);

            const auto* root = a_camera.cameraRoot.get();
            const auto& world = root ? root->world : RE::NiTransform{};
            a_csv.Vec("cam_", world.translate, root != nullptr);
            a_csv.Vec("fwd_", world.rotate * RE::NiPoint3{ 0.0F, 1.0F, 0.0F }, root != nullptr);
            a_csv.Vec("up_", world.rotate * RE::NiPoint3{ 0.0F, 0.0F, 1.0F }, root != nullptr);
            // The rendered view direction, independent of the root node's axis convention.
            RE::NiPoint3 rayOrigin;
            RE::NiPoint3 ray;
            auto* view = RE::Main::WorldRootCamera();
            if (view) {
                view->ViewPointToRay(0.5F, 0.5F, std::addressof(rayOrigin), std::addressof(ray));
            }
            a_csv.Vec("ray_", ray, view != nullptr);
            a_csv.Num("fov", a_camera.worldFOV);

            static const DialogueCameraData none{};
            const auto* data = dialogueState ?
                reinterpret_cast<const DialogueCameraData*>(reinterpret_cast<const std::byte*>(dialogueState) + sizeof(RE::ThirdPersonState)) :
                std::addressof(none);
            const auto freeRotation = dialogueState ? static_cast<const RE::ThirdPersonState*>(dialogueState)->freeRotation : RE::NiPoint2{};
            a_csv.Id("d_shot", FormID(data->shot));
            a_csv.Id("d_path", FormID(data->path));
            a_csv.Int("d_act", data->action);
            a_csv.Int("d_newact", data->newAction);
            a_csv.Num("d_timer", data->cameraTimer);
            a_csv.Num("d_mintimer", data->cameraMinTimer);
            a_csv.Num("d_play", data->playbackTimer);
            a_csv.Num("d_nextscene", data->nextSceneTimer);
            a_csv.Int("d_zoom", data->zoom);
            a_csv.Id("d_tgt", FormID(data->target));
            a_csv.Id("d_spk", FormID(data->speaker));
            a_csv.Id("d_lis", FormID(data->listener));
            a_csv.Id("d_pri", FormID(data->primary));
            a_csv.Id("d_evt", FormID(data->eventCamRef));
            a_csv.Int("d_flags",
                (data->controlsReenabled ? 1 : 0) | (data->playOpening ? 2 : 0) | (data->changedSpeakerAndListener ? 4 : 0) |
                    (data->enteredFrom1stP ? 8 : 0) | (data->allow1stP ? 16 : 0) | (data->playingEventCam ? 32 : 0));
            a_csv.Vec("d_t", data->translation);
            a_csv.Num("d_frx", freeRotation.x);
            a_csv.Num("d_fry", freeRotation.y);
            a_ids.push_back(FormID(data->shot));
            a_ids.push_back(FormID(data->path));

            const auto* context = ShotContext();
            const bool hasContext = context != nullptr;
            const auto* locationNode = hasContext ? context->locationNode : nullptr;
            const auto* targetNode = hasContext ? context->targetNode : nullptr;
            a_csv.Text("c_locnode", NodeName(locationNode));
            a_csv.Vec("c_l", locationNode ? locationNode->world.translate : zero, locationNode != nullptr);
            a_csv.Text("c_tgtnode", NodeName(targetNode));
            a_csv.Vec("c_t", targetNode ? targetNode->world.translate : zero, targetNode != nullptr);
            a_csv.Vec("c_ls", hasContext ? context->locationSpring.position : zero, hasContext);
            a_csv.Vec("c_ts", hasContext ? context->targetSpring.position : zero, hasContext);
            a_csv.Vec("c_o", hasContext ? context->currentCameraPos : zero, hasContext);
            a_csv.Num("c_yaw", hasContext ? context->cameraPosYaw : 0.0F, hasContext);
            a_csv.Num("c_pitch", hasContext ? context->cameraPosPitch : 0.0F, hasContext);
            a_csv.Id("c_att", hasContext ? FormID(context->attackerRef.get().get()) : 0);
            a_csv.Id("c_trg", hasContext ? FormID(context->targetRef.get().get()) : 0);
            a_csv.Int("c_user", hasContext ? context->camUser : -1);
            a_csv.Int("c_reset", hasContext && context->resetSprings);

            a_csv.Num("s_force", a_statics.forceResponseTimer);
            a_csv.Num("s_skip", a_statics.skipShortLineTime);
            a_csv.Int("s_resp", a_statics.responseSeq);

            auto* player = RE::PlayerCharacter::GetSingleton();
            ActorColumns(a_csv, "n_", DialogueNpc(topics, *data, player), a_ids);
            ActorColumns(a_csv, "p_", player, a_ids);
        }

        std::string Describe(std::uint32_t a_formID)
        {
            auto* form = RE::TESForm::GetFormByID(a_formID);
            if (!form) {
                return std::format("{:08X} <not loaded>", a_formID);
            }
            if (auto* ref = form->As<RE::TESObjectREFR>()) {
                auto* base = ref->data.objectReference;
                return std::format("{:08X} ref of {:08X} {}", a_formID, FormID(base), DevToolsService::LookupEditorID(base));
            }
            auto out = std::format("{:08X} {}", a_formID, DevToolsService::LookupEditorID(form));
            if (auto* shot = form->As<RE::BGSCameraShot>()) {
                const auto& data = shot->data;
                out += std::format(" action={} location={} target={} flags=0x{:X} locationSpring={} targetSpring={} min={} max={} betweenActors={} model={}",
                    data.cameraAction.underlying(), data.location.underlying(), data.target.underlying(), data.flags,
                    data.locationSpring, data.targetSpring, data.minTime, data.maxTime, data.targetPercentBetweenActors, shot->GetModel());
            }
            return out;
        }

        double Seconds()
        {
            static const auto start = std::chrono::steady_clock::now();
            return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        }

        class Recorder final :
            public RE::BSTEventSink<RE::MenuOpenCloseEvent>,
            public RE::BSTEventSink<RE::TESTopicInfoEvent>
        {
        public:
            static Recorder& Get()
            {
                static Recorder instance;
                return instance;
            }

            RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent& a_event, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
            {
                if (a_event.menuName == RE::DialogueMenu::MENU_NAME) {
                    Queue(a_event.opening ? "menu_open" : "menu_close", std::string{ RE::DialogueMenu::MENU_NAME }, 0);
                }
                return RE::BSEventNotifyControl::kContinue;
            }

            RE::BSEventNotifyControl ProcessEvent(const RE::TESTopicInfoEvent& a_event, RE::BSTEventSource<RE::TESTopicInfoEvent>*) override
            {
                const auto begin = a_event.eventType == RE::TESTopicInfoEvent::EventType::kBegin;
                Queue(begin ? "info_begin" : "info_end",
                    std::format("speaker={:08X} info={:08X}", FormID(a_event.speakerRef.get()), a_event.topicInfoFormID),
                    a_event.topicInfoFormID);
                return RE::BSEventNotifyControl::kContinue;
            }

            // Main thread, right after PlayerCamera::UpdateCamera.
            void Sample(RE::PlayerCamera& a_camera)
            {
                const auto now = Seconds();
                ++frame_;
                const auto* state = a_camera.currentState.get();
                const auto* topics = RE::MenuTopicManager::GetSingleton();
                if ((state && state == a_camera.cameraStates[RE::CameraState::kDialogue].get()) || (topics && topics->menuOpen)) {
                    lastActive_ = now;
                }
                const bool active = now - lastActive_ <= kRollSeconds;
                if (active && !out_.is_open() && !failed_) {
                    Open(a_camera, now);
                }

                const int stateId = state ? static_cast<int>(state->id.underlying()) : -1;
                if (stateId != lastState_) {
                    Emit({ now, true, Event(now, "state", std::format("{} -> {}", lastState_, stateId)), {} });
                    lastState_ = stateId;
                }
                Drain();
                if (const auto* response = CurrentResponse(); response != lastResponse_) {
                    lastResponse_ = response;
                    ++responseSeq_;
                }

                Row row{ now, false, {}, {} };
                Csv csv(false);
                Columns(csv, a_camera, { ForceResponseTimer(), SkipShortLineTime(), responseSeq_ }, row.ids);
                row.text = std::format("{:.4f},{},F,,,", now, frame_) + csv.Line();
                Emit(std::move(row));

                if (out_.is_open() && !active) {
                    Close();
                }
                if (!out_.is_open()) {
                    std::erase_if(preroll_, [now](const Row& a_row) {
                        return now - a_row.time > (a_row.event ? kEventPrerollSeconds : kRollSeconds);
                    });
                }
            }

        private:
            struct Row {
                double                     time;
                bool                       event;
                std::string                text;
                std::vector<std::uint32_t> ids;
            };

            struct Queued {
                double        time;
                const char*   event;
                std::string   detail;
                std::uint32_t formID;
            };

            Recorder() = default;

            std::string Event(double a_time, std::string_view a_event, std::string_view a_detail) const
            {
                auto text = std::format("{:.4f},{},E,{},", a_time, frame_, a_event);
                AppendField(text, a_detail);
                return text;
            }

            void Queue(const char* a_event, std::string a_detail, std::uint32_t a_formID)
            {
                std::scoped_lock lock(queueLock_);
                queued_.push_back({ Seconds(), a_event, std::move(a_detail), a_formID });
            }

            void Drain()
            {
                std::vector<Queued> queued;
                {
                    std::scoped_lock lock(queueLock_);
                    queued.swap(queued_);
                }
                for (auto& entry : queued) {
                    Emit({ entry.time, true, Event(entry.time, entry.event, entry.detail), { entry.formID } });
                }
            }

            // EditorIDs and camera shot settings for the FormIDs a row refers to, once per file.
            void Name(std::uint32_t a_formID, double a_time)
            {
                if (a_formID && named_.insert(a_formID).second) {
                    Write(Event(a_time, "name", Describe(a_formID)));
                }
            }

            void Write(const std::string& a_text)
            {
                out_ << a_text << '\n';
                // Every row reaches the OS at once, so a crash keeps the trace up to its last frame.
                out_.flush();
            }

            void Emit(Row a_row)
            {
                if (!out_.is_open()) {
                    preroll_.push_back(std::move(a_row));
                    return;
                }
                for (const auto id : a_row.ids) {
                    Name(id, a_row.time);
                }
                Write(a_row.text);
            }

            void Open(RE::PlayerCamera& a_camera, double a_now)
            {
                const auto directory = fusionframework::paths::DataDir("FusionTools") / "DialogueCamera";
                std::error_code error;
                std::filesystem::create_directories(directory, error);
                const auto clock = std::time(nullptr);
                std::tm local{};
                localtime_s(&local, &clock);
                char stamp[32]{};
                std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &local);
                path_ = directory / std::format("dialogue_camera_{}.csv", stamp);
                out_.open(path_, std::ios::out | std::ios::trunc);
                if (!out_) {
                    failed_ = true;
                    REX::WARN("FusionTools dialogue camera trace: cannot write {}; trace stopped", path_.string());
                    return;
                }
                Csv header(true);
                std::vector<std::uint32_t> ignored;
                Columns(header, a_camera, {}, ignored);
                Write("t,frame,row,event,detail," + header.Line());
                named_.clear();
                for (const auto& row : preroll_) {
                    for (const auto id : row.ids) {
                        Name(id, a_now);
                    }
                }
                for (const auto& row : preroll_) {
                    Write(row.text);
                }
                preroll_.clear();
                REX::INFO("FusionTools dialogue camera trace: recording {}", path_.string());
            }

            void Close()
            {
                out_.close();
                REX::INFO("FusionTools dialogue camera trace: closed {}", path_.string());
            }

            std::ofstream                     out_;
            std::filesystem::path             path_;
            std::vector<Row>                  preroll_;
            std::unordered_set<std::uint32_t> named_;
            std::mutex                        queueLock_;
            std::vector<Queued>               queued_;
            const void*                       lastResponse_{ nullptr };
            std::uint64_t                     frame_{ 0 };
            double                            lastActive_{ -1e9 };
            std::uint32_t                     responseSeq_{ 0 };
            int                               lastState_{ -2 };
            bool                              failed_{ false };
        };

        bool armed = false;
    }

    void DialogueCameraTrace::Sample(RE::PlayerCamera& a_camera)
    {
        if (armed) {
            Recorder::Get().Sample(a_camera);
        }
    }

    void DialogueCameraTrace::Install()
    {
        if (std::exchange(armed, true)) {
            return;
        }
        auto& recorder = Recorder::Get();
        if (auto* ui = RE::UI::GetSingleton()) {
            ui->GetEventSource<RE::MenuOpenCloseEvent>()->RegisterSink(&recorder);
        }
        if (auto* topics = RE::TESTopicInfoEvent::GetEventSource()) {
            topics->RegisterSink(&recorder);
        }
        REX::INFO("FusionTools dialogue camera trace armed; CSVs go to {}",
            (fusionframework::paths::DataDir("FusionTools") / "DialogueCamera").string());
    }
}
