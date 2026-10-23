// Evidence-only plugin: leaves the deployed Input/backend binaries intact.
#include <SKSE/SKSE.h>
#include <spdlog/sinks/basic_file_sink.h>
#include "../src/AFWTargetAllocationAudit.h"
SKSEPluginLoad(const SKSE::LoadInterface* skse){
    SKSE::Init(skse);
    auto path=SKSE::log::log_directory();if(!path)return false;
    *path/="AFWTargetDomainAudit.log";
    auto sink=std::make_shared<spdlog::sinks::basic_file_sink_mt>(path->string(),true);
    auto logger=std::make_shared<spdlog::logger>("AFWTargetDomainAudit",std::move(sink));
    logger->set_level(spdlog::level::info);logger->flush_on(spdlog::level::info);spdlog::set_default_logger(std::move(logger));
    afw_target_audit::Audit::EarlyInstall();
    auto messages=SKSE::GetMessagingInterface();
    if(messages)messages->RegisterListener([](SKSE::MessagingInterface::Message* m){if(m)afw_target_audit::Audit::Checkpoint(m->type);});
    return true;
}
