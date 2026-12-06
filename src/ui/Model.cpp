#include "ui/Model.h"

namespace fusiontools::ui {
    namespace {
        constexpr std::size_t kMaxSelections = 100;

        JsonPtr Freeze(nlohmann::json value) { return std::make_shared<const nlohmann::json>(std::move(value)); }
    }

    std::string SelectionKey(const nlohmann::json& report) {
        if (report.contains("captureID")) return "click|" + report["captureID"].dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
        const auto reference = report.value("reference", nlohmann::json::object());
        return report.value("capturedAt", "") + "|" + reference.value("formID", "");
    }

    Model& Model::Get() {
        static Model instance;
        return instance;
    }

    void Model::Set(Channel channel, nlohmann::json value) {
        auto frozen = Freeze(std::move(value));
        std::scoped_lock guard(mutex_);
        channels_[static_cast<std::size_t>(channel)] = std::move(frozen);
        ++revision_;
    }

    JsonPtr Model::Get(Channel channel) const {
        std::scoped_lock guard(mutex_);
        return channels_[static_cast<std::size_t>(channel)];
    }

    void Model::SetCatalogPage(nlohmann::json page) {
        auto kind = page.value("kind", "");
        auto frozen = Freeze(std::move(page));
        std::scoped_lock guard(mutex_);
        catalogPages_[std::move(kind)] = std::move(frozen);
        ++revision_;
    }

    JsonPtr Model::CatalogPage(std::string_view kind) const {
        std::scoped_lock guard(mutex_);
        const auto found = catalogPages_.find(kind);
        return found == catalogPages_.end() ? nullptr : found->second;
    }

    void Model::SetQuestDetails(nlohmann::json details) {
        auto formID = details.value("formID", "");
        auto frozen = Freeze(std::move(details));
        std::scoped_lock guard(mutex_);
        questDetails_[std::move(formID)] = std::move(frozen);
        ++revision_;
    }

    JsonPtr Model::QuestDetails(std::string_view formID) const {
        std::scoped_lock guard(mutex_);
        const auto found = questDetails_.find(formID);
        return found == questDetails_.end() ? nullptr : found->second;
    }

    void Model::AddSelection(nlohmann::json report) {
        if (!report.is_object() || !report.contains("reference")) return;
        const auto key = SelectionKey(report);
        auto frozen = Freeze(std::move(report));
        std::scoped_lock guard(mutex_);
        std::erase_if(selections_, [&](const JsonPtr& item) { return SelectionKey(*item) == key; });
        selections_.push_front(std::move(frozen));
        if (selections_.size() > kMaxSelections) selections_.pop_back();
        ++revision_;
    }

    std::vector<JsonPtr> Model::Selections() const {
        std::scoped_lock guard(mutex_);
        return {selections_.begin(), selections_.end()};
    }

    void Model::AddResult(nlohmann::json result) {
        auto frozen = Freeze(std::move(result));
        std::scoped_lock guard(mutex_);
        lastResult_ = {std::move(frozen), lastResult_.serial + 1, std::chrono::steady_clock::now()};
        ++revision_;
    }

    ActionResult Model::LastResult() const {
        std::scoped_lock guard(mutex_);
        return lastResult_;
    }

    std::uint64_t Model::Revision() const {
        std::scoped_lock guard(mutex_);
        return revision_;
    }
}
