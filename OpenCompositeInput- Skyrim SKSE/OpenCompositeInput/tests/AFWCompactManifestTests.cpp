#include "AFWCompactFeatureFixture.h"
#include "../src/AFWNativeExecutionCapture.h"
#include <memory>
using JSON=nlohmann::json;

static std::string HashFile(const std::filesystem::path& path){
    const auto bytes=Read(path);afw_compact_shader::Digest hash{};
    Check(afw_compact_shader::Hash({reinterpret_cast<const uint8_t*>(bytes.data()),bytes.size()},hash),"file hash");
    return afw_compact_shader::Hex(hash);
}
static std::string Load(const std::filesystem::path& manifest,const std::filesystem::path& report){
    try{afw_compact_trial::Trial trial;trial.Initialize(manifest,report);
        Check(trial.Requested(),"trial requested");return {};}
    catch(const std::exception& e){return e.what();}
}
static void Create(ID3D11Device* d,UINT stage,const JSON& record){
    const auto bytes=afw_compact_trial::Binary(record);
    if(stage==0){Ptr<ID3D11VertexShader> s;HR(d->CreateVertexShader(bytes.data(),bytes.size(),nullptr,&s),"manifest vertex shader");}
    else if(stage==1){Ptr<ID3D11PixelShader> s;HR(d->CreatePixelShader(bytes.data(),bytes.size(),nullptr,&s),"manifest pixel shader");}
    else if(stage==2){Ptr<ID3D11ComputeShader> s;HR(d->CreateComputeShader(bytes.data(),bytes.size(),nullptr,&s),"manifest compute shader");}
    else Check(false,"manifest shader stage");
}
int main(int argc,char** argv)try{
    Check(argc==5,"hardware|warp manifest rejected-manifest report");
    const bool warp=std::string(argv[1])=="warp";Check(warp||std::string(argv[1])=="hardware","device");
    const std::filesystem::path manifest=argv[2],control=argv[3],report=argv[4];
    const auto scratch=std::filesystem::path(report.string()+".assets");std::filesystem::create_directories(scratch);
    const auto job=JSON::parse(Read(manifest));
    const auto controlReason=Load(control,scratch/"rejected.jsonl");
    Check(controlReason=="trial_raster_phase_bank","reproduce actual rejected deployment");
    const auto candidateReason=Load(manifest,scratch/"accepted.jsonl");
    if(!candidateReason.empty())throw std::runtime_error("actual manifest rejected: "+candidateReason);
    bool nativeMaterialBankTested=false;
    if(job.contains("nativeMaterialPrograms")){
        {std::ifstream in(scratch/"accepted.jsonl");JSON header;in>>header;
            Check(header["nativeMaterialPrograms"]==job["nativeMaterialPrograms"].size(),"native material library loaded");}
        for(UINT mode=0;mode<5;++mode){auto invalid=job;const char* reason="trial_native_material_bank_contract";
            if(mode==0){invalid["nativeMaterialPrograms"]=JSON::array();reason="trial_native_material_bank_size";}
            if(mode==1){invalid["nativeMaterialPrograms"].push_back(invalid["nativeMaterialPrograms"][0]);reason="trial_native_material_bank_duplicate";}
            if(mode==2)invalid["nativeMaterialPrograms"][0].erase("depthOnly");
            if(mode==3)invalid["nativeMaterialPrograms"][0]["probeRasterPhase"]=true;
            if(mode==4)invalid["nativeMaterialPrograms"][0]["cameras"][0]=invalid["nativeMaterialPrograms"][0]["depthOnly"];
            const auto path=scratch/("native-material-"+std::to_string(mode)+".json");{std::ofstream out(path);out<<invalid.dump();}
            Check(Load(path,scratch/"native-material-rejected.jsonl")==reason,"native material library boundary");
        }nativeMaterialBankTested=true;
    }
    if(job.value("nativeGeometryDepthOwner",false)){
        for(UINT mask:{1u,2u}){auto selected=job;selected["executionEyeMask"]=mask;
            selected["minimumRasterSamples"]=1000000;selected["nativeScreenShadowMaterialControl"]=false;
            const auto path=scratch/("selected-"+std::to_string(mask)+".json");{std::ofstream out(path);out<<selected.dump();}
            Check(Load(path,scratch/"selected-accepted.jsonl").empty(),"selected eye manifest accepted");
            {std::ifstream in(scratch/"selected-accepted.jsonl");JSON header;in>>header;Check(header["activeEyeMask"]==mask,"explicit eye reported");}
        }
        for(const auto value:JSON::array({0,4,-1,"1",1.5})){auto invalid=job;invalid["executionEyeMask"]=value;
            const auto path=scratch/"invalid-eye.json";{std::ofstream out(path);out<<invalid.dump();}
            Check(Load(path,scratch/"invalid-eye-rejected.jsonl")=="trial_eye_mask","invalid eye mask rejected");}
    }
    bool alternatingHistoryPolicyTested=false;
    if(job.value("alternateRealEyes",false)){
        {std::ifstream in(scratch/"accepted.jsonl");JSON header;in>>header;
            Check(header["alternateRealEyes"]==true&&header["historyEyePolicy"]=="previous_real_eye","rolling real-eye history reported");}
        auto invalid=job;invalid["executionEyeMask"]=3;
        const auto path=scratch/"invalid-alternating.json";{std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"invalid-alternating.jsonl")=="trial_alternating_history_policy","alternating requires single eye");
        alternatingHistoryPolicyTested=true;
    }
    bool finishedWarpPolicyTested=false;
    if(job.value("finishedWorldWarp",false)){
        auto invalid=job;invalid["finishedWarpPrograms"].erase(invalid["finishedWarpPrograms"].begin());
        const auto path=scratch/"warp-programs.json";{std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"warp-programs-rejected.jsonl")=="trial_finished_warp_programs","complete warp program set required");
        invalid=job;invalid["finishedWarpPrograms"][0]["entry"]="wrong";
        {std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"warp-entry-rejected.jsonl")=="trial_finished_warp_entry","ordered warp entries required");
        finishedWarpPolicyTested=true;
    }
    bool finishedPlayerPolicyTested=false;
    if(job.value("finishedPlayerGeometry",false)){
        {std::ifstream in(scratch/"accepted.jsonl");JSON header;in>>header;
            Check(header["finishedPlayerGeometry"]==true,"player geometry capture reported");}
        auto invalid=job;invalid["finishedWorldWarp"]=false;
        const auto path=scratch/"invalid-player-geometry.json";{std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"invalid-player-geometry.jsonl")=="trial_finished_player_policy","player geometry requires private finished frame");
        finishedPlayerPolicyTested=true;
    }
    bool referenceCapturePolicyTested=false;
    bool finishedReconstructionPolicyTested=false;
    if(job.value("finishedPlayerReconstruction",false)){
        const auto path=scratch/"invalid-player-reconstruction.json";
        auto invalid=job;invalid["finishedPlayerGeometry"]=false;
        {std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"invalid-player-reconstruction.jsonl")=="trial_finished_player_reconstruction_policy","reconstruction requires retained geometry");
        invalid=job;invalid["finishedPlayerPrograms"].erase(invalid["finishedPlayerPrograms"].begin());
        {std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"invalid-player-programs.jsonl")=="trial_finished_player_programs","all player programs required");
        invalid=job;invalid["finishedPlayerPrograms"][0]["entry"]="mask";
        {std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"invalid-player-entry.jsonl")=="trial_finished_player_entry","player program order checked");
        finishedReconstructionPolicyTested=true;
    }
    bool finishedUIPolicyTested=false;
    if(job.value("finishedTargetUI",false)){
        const auto path=scratch/"invalid-target-ui.json";
        auto invalid=job;invalid["finishedPlayerReconstruction"]=false;
        invalid.erase("finishedBackgroundProgram"); // isolate the UI prerequisite from the optional background prerequisite
        {std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"invalid-target-ui.jsonl")=="trial_finished_ui_policy","target UI requires reconstructed world/player");
        invalid=job;invalid["finishedUIPrograms"].erase(invalid["finishedUIPrograms"].begin());
        {std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"invalid-target-ui-count.jsonl")=="trial_finished_ui_programs","all target UI programs required");
        invalid=job;invalid["finishedUIPrograms"][0]["entry"]="Pixel";
        {std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"invalid-target-ui-entry.jsonl")=="trial_finished_ui_entry","target UI program order checked");
        finishedUIPolicyTested=true;
    }
    bool backgroundPolicyTested=false;
    if(job.contains("finishedBackgroundProgram")){
        {std::ifstream in(scratch/"accepted.jsonl");JSON header;in>>header;Check(header["finishedBackgroundRepair"]==true,"background repair reported");}
        auto invalid=job;invalid["finishedBackgroundProgram"]["entry"]="other";
        const auto path=scratch/"invalid-background.json";{std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"invalid-background.jsonl")=="trial_background_entry","background program entry validated");
        backgroundPolicyTested=true;
    }
    bool finishedPairPolicyTested=false;
    if(job.value("finishedPairPublication",false)){
        {std::ifstream in(scratch/"accepted.jsonl");JSON header;in>>header;Check(header["finishedPairPublication"]==true,"pair publication reported");}
        auto invalid=job;invalid["finishedTargetUI"]=false;
        const auto path=scratch/"invalid-pair.json";{std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"invalid-pair.jsonl")=="trial_finished_pair_policy","pair requires completed target UI");
        finishedPairPolicyTested=true;
    }
    bool finishedBoundaryPolicyTested=false;
    if(job.value("finishAtUIReturn",false)){
        {std::ifstream in(scratch/"accepted.jsonl");JSON header;in>>header;Check(header["finishAtUIReturn"]==true,"same-frame completion reported");}
        auto invalid=job;invalid["finishedPairPublication"]=false;
        const auto path=scratch/"invalid-finished-boundary.json";{std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"invalid-finished-boundary.jsonl")=="trial_finished_boundary_policy","completion requires pair publication");
        finishedBoundaryPolicyTested=true;
    }
    bool submissionPairPolicyTested=false;
    if(job.value("submissionPairProbe",false)){
        auto invalid=job;invalid["finishAtUIReturn"]=false;
        const auto path=scratch/"invalid-submission-pair.json";{std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"invalid-submission-pair.jsonl")=="trial_submission_pair_policy","submission requires same-frame completion");
        submissionPairPolicyTested=true;
    }
    bool submissionReferencePolicyTested=false;
    if(job.value("submissionBoundaryReference",false)){
        auto invalid=job;invalid["submissionPairProbe"]=false;
        const auto path=scratch/"invalid-submission-reference.json";{std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"invalid-submission-reference.jsonl")=="trial_submission_reference_policy","native submission reference needs its consumer");
        submissionReferencePolicyTested=true;
    }
    bool submissionDisplayPolicyTested=false;
    if(job.value("submissionPairDisplay",false)){
        {std::ifstream in(scratch/"accepted.jsonl");JSON header;in>>header;Check(header["submissionPairDisplay"]==true,"display route reported");}
        for(UINT mode=0;mode<2;++mode){auto invalid=job;
            if(mode==0)invalid["submissionBoundaryReference"]=false;else invalid["alternateRealEyes"]=false;
            const auto path=scratch/("invalid-display-"+std::to_string(mode)+".json");{std::ofstream out(path);out<<invalid.dump();}
            Check(Load(path,scratch/"invalid-display.jsonl")==(mode==0?"trial_submission_display_policy":"trial_reduced_capture_policy"),"display test requires boundary reference and alternating physical eyes");
        }submissionDisplayPolicyTested=true;
    }
    bool submissionHistoryPolicyTested=false;
    if(job.value("submissionHistoryRequired",false)){
        {std::ifstream in(scratch/"accepted.jsonl");JSON header;in>>header;
            Check(header["submissionHistoryRequired"]==true,"history readiness policy reported");}
        auto invalid=job;invalid["submissionPairDisplay"]=false;
        const auto path=scratch/"invalid-history-display.json";{std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"invalid-history-display.jsonl")=="trial_submission_history_policy","history gate requires private pair display");
        afw_compact_trial::Trial cold;cold.Initialize(manifest,scratch/"cold-display.jsonl");
        Check(!cold.SubmissionDisplayRequested(),"no reconstructed frame means no private display");
        submissionHistoryPolicyTested=true;
    }
    bool finishedTransferPolicyTested=false;
    if(job.value("finishedSourceTransfer",false)){
        {std::ifstream in(scratch/"accepted.jsonl");JSON header;in>>header;
            Check(header["finishedSourceTransfer"]==true,"source transfer reported");}
        auto invalid=job;invalid["finishAtUIReturn"]=false;invalid["submissionPairProbe"]=false;
        invalid["submissionBoundaryReference"]=false;invalid["submissionPairDisplay"]=false;invalid["submissionHistoryRequired"]=false;
        const auto path=scratch/"invalid-source-transfer.json";{std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"invalid-source-transfer.jsonl")=="trial_finished_transfer_policy","source transfer requires final UI return");
        finishedTransferPolicyTested=true;
    }
    bool producerStoragePolicyTested=false;
    if(job.value("reusableProducerStorage",false)){
        {std::ifstream in(scratch/"accepted.jsonl");JSON header;in>>header;Check(header["reusableProducerStorage"]==true,"producer storage reported");}
        auto invalid=job;invalid["finishedSourceTransfer"]=false;
        const auto path=scratch/"invalid-producer-storage.json";{std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"invalid-producer-storage.jsonl")=="trial_producer_storage_policy","pooled producer requires immutable source transfer");producerStoragePolicyTested=true;
    }
    bool producerProgramPolicyTested=false;
    if(job.value("reusableProducerPrograms",false)){
        {std::ifstream in(scratch/"accepted.jsonl");JSON header;in>>header;Check(header["reusableProducerPrograms"]==true,"program storage reported");}
        auto invalid=job;invalid["reusableProducerStorage"]=false;
        const auto path=scratch/"invalid-producer-programs.json";{std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"invalid-producer-programs.jsonl")=="trial_producer_program_policy","program reuse requires protected producer storage");producerProgramPolicyTested=true;
    }
    bool finishedWaterEvidencePolicyTested=false;
    bool reflectionCachePolicyTested=false;
    bool producerReadAuditPolicyTested=false;
    if(job.value("producerReadAudit",false)){
        for(const char* key:{"replacementAccessAudit","gpuWorkReplay"}){
            auto bad=job;bad[key]=std::string(key)=="gpuWorkReplay";
            const auto path=scratch/(std::string("invalid-producer-read-")+key+".json");{std::ofstream out(path);out<<bad.dump();}
            Check(Load(path,scratch/"invalid-producer-read.jsonl")=="trial_producer_read_audit_policy","read audit requires access evidence and exclusive observer ownership");
        }
        producerReadAuditPolicyTested=true;
    }
    bool gpuWorkReplayPolicyTested=false;
    if(job.value("gpuWorkReplay",false)){
        for(bool missingCache:{false,true}){auto invalid=job;
            if(missingCache)invalid["cacheProducerReflection"]=false;else invalid["producerContinuationFrames"]=2;
            const auto path=scratch/"invalid-gpu-replay.json";{std::ofstream out(path);out<<invalid.dump();}
            Check(Load(path,path.string()+".jsonl")=="trial_gpu_work_replay_policy","GPU replay requires bounded protected producer");}
        gpuWorkReplayPolicyTested=true;
    }
    if(job.value("cacheProducerReflection",false)){
        auto invalid=job;invalid["producerContinuationFrames"]=0;
        const auto path=scratch/"invalid-reflection-cache.json";{std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,path.string()+".jsonl")=="trial_reflection_cache_policy","reflection cache requires the protected live producer path");
        reflectionCachePolicyTested=true;
    }
    bool producerContinuationPolicyTested=false;
    if(job.value("producerContinuationFrames",0u)){
        {std::ifstream in(scratch/"accepted.jsonl");JSON header;in>>header;
            Check(header["producerContinuationFrames"]==job["producerContinuationFrames"],"continuation has explicit bounded frame count");}
        for(const auto field:{"observeSavedSubmissionOnly","submissionHistoryRequired"}){
            auto invalid=job;invalid[field]=false;
            const auto path=scratch/(std::string("invalid-continuation-")+field+".json");{std::ofstream out(path);out<<invalid.dump();}
            Check(Load(path,path.string()+".jsonl")=="trial_producer_continuation_policy","continuation preserves complete submission and temporal validation");
        }
        auto invalid=job;invalid["producerContinuationFrames"]=33;
        const auto path=scratch/"invalid-continuation-limit.json";{std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,path.string()+".jsonl")=="trial_producer_continuation_policy","unbounded continuation rejected");
        producerContinuationPolicyTested=true;
    }
    bool submissionObservationPolicyTested=false;
    if(job.value("observeSavedSubmissionOnly",false)){
        {std::ifstream in(scratch/"accepted.jsonl");JSON header;in>>header;Check(header["observeSavedSubmissionOnly"]==true,"submission observation policy reported");}
        auto invalid=job;invalid["reusableProducerPrograms"]=false;
        const auto path=scratch/"invalid-submission-observation.json";{std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"invalid-submission-observation.jsonl")=="trial_submission_observation_policy","observation-free submission requires retained producer state");submissionObservationPolicyTested=true;
    }
    if(job.value("finishedWaterEvidence",false)){
        {std::ifstream in(scratch/"accepted.jsonl");JSON header;in>>header;Check(header["finishedWaterEvidence"]==true,"water evidence reported");}
        auto invalid=job;invalid["finishedSourceTransfer"]=false;invalid["reusableProducerStorage"]=false;invalid["reusableProducerPrograms"]=false;
        const auto path=scratch/"invalid-water-evidence.json";{std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"invalid-water-evidence.jsonl")=="trial_finished_water_evidence_policy","water evidence requires finished source transfer");
        finishedWaterEvidencePolicyTested=true;
    }
    bool waterMotionEyePolicyTested=false;
    if(job.value("waterMotionEyeAlias",false)){
        {std::ifstream in(scratch/"accepted.jsonl");JSON header;in>>header;Check(header["waterMotionEyeAlias"]==true,"water motion alias reported");}
        auto invalid=job;invalid["finishedWaterEvidence"]=false;invalid["finishedWaterRefractionEvidence"]=false;
        const auto path=scratch/"invalid-water-motion-eye.json";{std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"invalid-water-motion-eye.jsonl")=="trial_water_motion_eye_policy","water motion alias requires evidence-qualified single-eye owner");
        waterMotionEyePolicyTested=true;
    }
    bool waterRefractionEvidencePolicyTested=false;
    if(job.value("finishedWaterRefractionEvidence",false)){
        {std::ifstream in(scratch/"accepted.jsonl");JSON header;in>>header;Check(header["finishedWaterRefractionEvidence"]==true,"water refraction evidence reported");}
        auto invalid=job;invalid["finishedWaterEvidence"]=false;invalid["waterMotionEyeAlias"]=false;
        const auto path=scratch/"invalid-water-refraction-evidence.json";{std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"invalid-water-refraction-evidence.jsonl")=="trial_finished_water_refraction_policy","refraction evidence requires water boundary capture");
        waterRefractionEvidencePolicyTested=true;
    }
    bool waterDetailPolicyTested=false;
    if(job.contains("finishedWaterDetailProgram")){
        {std::ifstream in(scratch/"accepted.jsonl");JSON header;in>>header;Check(header["finishedWaterDetail"]==true,"water detail reported");}
        for(UINT mode=0;mode<2;++mode){auto invalid=job;
            if(mode==0)invalid["waterMotionEyeAlias"]=false;
            else invalid["finishedWaterDetailProgram"]["entry"]="invalid";
            const auto path=scratch/("invalid-water-detail-"+std::to_string(mode)+".json");{std::ofstream out(path);out<<invalid.dump();}
            Check(Load(path,scratch/"invalid-water-detail.jsonl")==
                (mode==0?"trial_finished_water_detail_policy":"trial_finished_water_detail_shader"),"water detail requires current private sources and cached compute program");
        }waterDetailPolicyTested=true;
    }
    bool waterColorDisparityPolicyTested=false;
    if(job.value("finishedWaterColorDisparity",false)){
        {std::ifstream in(scratch/"accepted.jsonl");JSON header;in>>header;Check(header["finishedWaterColorDisparity"]==true,"water color disparity reported");}
        auto invalid=job;invalid.erase("finishedWaterDetailProgram");const auto path=scratch/"invalid-water-color-disparity.json";{std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"invalid-water-color-disparity.jsonl")=="trial_water_color_disparity_policy","coherent water lookup requires validated water program");waterColorDisparityPolicyTested=true;
    }
    if(!job.value("captureReferenceControls",true)){
        {std::ifstream in(scratch/"accepted.jsonl");JSON header;in>>header;
            Check(header["captureReferenceControls"]==false,"reference policy reported");}
        for(UINT mode=0;mode<3;++mode){auto invalid=job;
            if(mode==0)invalid["captureImageComparisons"]=true;
            if(mode==1)invalid["nativeScreenShadowAudit"]=true;
            if(mode==2)invalid["nativeForwardMatchedAudit"]=true;
            const auto path=scratch/("invalid-reference-"+std::to_string(mode)+".json");{std::ofstream out(path);out<<invalid.dump();}
            Check(Load(path,scratch/"invalid-reference.jsonl")=="trial_reference_capture_policy","omitted references require reduced capture without reference audits");
        }referenceCapturePolicyTested=true;
    }
    bool reducedCapturePolicyTested=false;
    if(!job.value("captureImageComparisons",true)){
        {std::ifstream in(scratch/"accepted.jsonl");JSON header;in>>header;
            Check(header["captureImageComparisons"]==false,"reduced readback policy reported");}
        auto invalid=job;invalid["finishedOutputCapture"]=false;
        const auto path=scratch/"invalid-reduced-capture.json";{std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"invalid-reduced-capture.jsonl")=="trial_reduced_capture_policy","reduced audit requires bounded output capture");
        reducedCapturePolicyTested=true;
    }
    bool deferredCoordinatePolicyTested=false;
    if(job.contains("deferredCoordinateProgram")){
        {std::ifstream in(scratch/"accepted.jsonl");JSON header;in>>header;
            Check(header["deferredCoordinateCameras"]==job["deferredCoordinateProgram"]["cameras"],"applied deferred camera provenance");}
        for(UINT mode=0;mode<4;++mode){auto invalid=job;std::string expected;
            if(mode==0){invalid["nativeLightingAudit"]=false;expected="trial_deferred_coordinate_policy";}
            if(mode==1){invalid["deferredCoordinateProgram"]["cameras"].erase(1);expected="trial_deferred_coordinate_identity";}
            if(mode==2){invalid["deferredCoordinateProgram"]["connectedCompute"]="burley_sss";expected="trial_deferred_coordinate_metadata";}
            if(mode==3){
                const auto& vertex=*std::find_if(job["programs"].begin(),job["programs"].end(),[](const auto& p){return p["stage"]==0;});
                invalid["deferredCoordinateProgram"]["cameras"][0]=vertex["cameras"][0];expected="trial_deferred_coordinate_abi";
            }
            const auto path=scratch/("deferred-coordinate-"+std::to_string(mode)+".json");
            {std::ofstream out(path);out<<invalid.dump();}
            Check(Load(path,scratch/"deferred-coordinate-rejected.jsonl")==expected,"deferred replacement boundary");
        }
        deferredCoordinatePolicyTested=true;
    }
    bool burleyCoordinatePolicyTested=false;
    if(job.contains("burleyCoordinateProgram")){
        {std::ifstream in(scratch/"accepted.jsonl");JSON header;in>>header;
            Check(header["burleyCoordinateCameras"]==job["burleyCoordinateProgram"]["cameras"],"applied Burley camera provenance");}
        for(UINT mode=0;mode<5;++mode){auto invalid=job;std::string expected;
            if(mode==0){invalid.erase("deferredCoordinateProgram");invalid["nativeLightingAudit"]=false;expected="trial_burley_coordinate_policy";}
            if(mode==1){invalid["burleyCoordinateProgram"]["cameras"].erase(1);expected="trial_burley_coordinate_identity";}
            if(mode==2){invalid["burleyCoordinateProgram"]["connectedCompute"]="deferred_composite";expected="trial_burley_coordinate_metadata";}
            if(mode==3){
                const auto& vertex=*std::find_if(job["programs"].begin(),job["programs"].end(),[](const auto& p){return p["stage"]==0;});
                invalid["burleyCoordinateProgram"]["cameras"][0]=vertex["cameras"][0];expected="trial_burley_coordinate_abi";
            }
            if(mode==4){invalid["burleyCoordinateProgram"]["original"]=invalid["deferredCoordinateProgram"]["original"];expected="trial_burley_coordinate_identity";}
            const auto path=scratch/("burley-coordinate-"+std::to_string(mode)+".json");
            {std::ofstream out(path);out<<invalid.dump();}
            Check(Load(path,scratch/"burley-coordinate-rejected.jsonl")==expected,"Burley replacement boundary");
        }
        burleyCoordinatePolicyTested=true;
    }
    const bool historySequencePolicyTested=job.value("connectedColorFrameLimit",1u)==4;
    if(historySequencePolicyTested){
        for(UINT mode=0;mode<3;++mode){auto invalid=job;
            const char* expected=nullptr;
            if(mode==0){invalid["connectedColorFrameLimit"]=3;expected="trial_color_frame_limit";}
            if(mode==1){invalid["connectedColorPhase"]=5;expected="trial_color_phase";}
            if(mode==2){invalid["nativeScreenShadowMaterialControl"]=true;expected="trial_screen_shadow_audit_policy";}
            auto path=scratch/("history-sequence-"+std::to_string(mode)+".json");
            {std::ofstream out(path);out<<invalid.dump();}
            Check(Load(path,scratch/"history-sequence-rejected.jsonl")==expected,"history sequence policy boundary");
        }
    }
    for(const JSON phase:{JSON(0),JSON(2),JSON(5),JSON(3.5),JSON("4")}){
        auto invalid=job;invalid["connectedColorPhase"]=phase;
        const auto path=scratch/"color-phase-policy.json";
        {std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"color-phase-rejected.jsonl")=="trial_color_phase","color phase must be world or menu");
    }
    bool soleWriterPolicyTested=false;
    if(job.value("nativeMaterialSoleWriter",false)){
        auto invalid=job;invalid["nativeCoordinateMaterials"]=false;
        const auto path=scratch/"sole-writer-policy.json";
        {std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"sole-writer-rejected.jsonl")=="trial_native_material_sole_writer_policy","sole writer requires material owner");
        soleWriterPolicyTested=true;
    }
    bool geometryPolicyTested=false;
    bool connectedUIPolicyTested=false;
    if(job.value("connectedUI",false)){
        auto invalid=job;invalid["connectedShadowMask"]=false;
        const auto path=scratch/"connected-ui-policy.json";
        {std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"connected-ui-rejected.jsonl")=="trial_connected_ui_policy","UI requires independent connected inputs");
        connectedUIPolicyTested=true;
    }
    bool connectedShadowPolicyTested=false;
    if(job.value("connectedShadowMask",false)){
        for(const char* field:{"nativeGeometryDepthOwner","nativeShadowMask"}){
            auto invalid=job;invalid[field]=false;
            const auto path=scratch/"connected-shadow-policy.json";
            {std::ofstream out(path);out<<invalid.dump();}
            Check(Load(path,scratch/"connected-shadow-rejected.jsonl")=="trial_connected_shadow_mask_policy","connected shadow requires both owners");
        }
        connectedShadowPolicyTested=true;
    }
    if(job.value("nativeGeometryDepthOwner",false)){
        auto invalid=job;invalid["nativeMaterialSoleWriter"]=false;invalid["nativeMaterialResidualDepth"]=false;
        const auto path=scratch/"geometry-depth-policy.json";
        {std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"geometry-depth-rejected.jsonl")=="trial_geometry_depth_owner_policy","geometry ownership requires native material ownership");
        geometryPolicyTested=true;
    }
    bool forwardPolicyTested=false;
    if(job.value("nativeForwardMaterials",false)){
        for(UINT mode=0;mode<2;++mode){
            auto invalid=job;
            if(mode==0)invalid["nativeMaterialOwnedDepthInputs"]=false;
            else {invalid["nativeGeometryDepthOwner"]=false;invalid["connectedShadowMask"]=false;invalid["connectedUI"]=false;}
            const auto path=scratch/("forward-policy-"+std::to_string(mode)+".json");
            {std::ofstream out(path);out<<invalid.dump();}
            Check(Load(path,scratch/"forward-rejected.jsonl")=="trial_forward_material_policy","forward requires owned geometry depth and sampled inputs");
        }
        forwardPolicyTested=true;
    }
    bool matchedForwardPolicyTested=false;
    if(job.value("nativeForwardMatchedAudit",false)){
        auto invalid=job;invalid["nativeForwardMaterials"]=false;
        const auto path=scratch/"matched-forward-policy.json";{std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"matched-forward-rejected.jsonl")=="trial_forward_audit_policy","forward audit cannot enable the producer implicitly");
        matchedForwardPolicyTested=true;
    }
    bool nativeWaterPolicyTested=false;
    bool matchedWaterPolicyTested=false;
    bool nativeLightingPolicyTested=false;
    if(job.value("nativeLightingAudit",false)){
        auto invalid=job;auto colors=invalid["connectedColorTargets"].get<std::vector<UINT>>();
        colors.erase(std::remove(colors.begin(),colors.end(),1u),colors.end());invalid["connectedColorTargets"]=colors;
        const auto path=scratch/"native-lighting-policy.json";{std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"native-lighting-rejected.jsonl")=="trial_native_lighting_audit_policy","lighting audit requires owned MAIN");
        nativeLightingPolicyTested=true;
    }
    bool nativeTerminalPolicyTested=false;
    if(job.value("nativeTerminalSampling",false)){
        // Other dependency guards can reject missing UI/depth earlier.
        auto invalid=job;invalid["nativeHDRSampling"]=false;const auto path=scratch/"native-terminal-policy.json";
        {std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"native-terminal-rejected.jsonl")=="trial_native_terminal_policy","terminal requires qualified post producers");
        nativeTerminalPolicyTested=true;
    }
    bool nativeHDRPolicyTested=false;
    if(job.value("nativeHDRSampling",false)){
        for(const char* field:{"nativeVolumetricSampling","connectedHDRReduction","connectedBloomFilters","connectedExposureHistory"}){
            auto invalid=job;invalid[field]=false;const auto path=scratch/"native-hdr-policy.json";{std::ofstream out(path);out<<invalid.dump();}
            const auto reason=Load(path,scratch/"native-hdr-rejected.jsonl");
            const auto expected=std::string_view(field)=="connectedHDRReduction"?"trial_exposure_history_policy":"trial_native_hdr_policy";
            Check(reason==expected,("native HDR dependency "+std::string(field)+": "+reason).c_str());
        }
        nativeHDRPolicyTested=true;
    }
    bool nativeVolumetricPolicyTested=false;
    if(job.value("nativeVolumetricSampling",false)){
        for(const char* field:{"nativeGaussianSampling","connectedVolumetricHistory"}){
            auto invalid=job;invalid[field]=false;const auto path=scratch/"native-volumetric-policy.json";{std::ofstream out(path);out<<invalid.dump();}
            Check(Load(path,scratch/"native-volumetric-rejected.jsonl")=="trial_native_volumetric_policy","native volume requires prior sampling and history");
        }
        nativeVolumetricPolicyTested=true;
    }
    bool nativeGaussianPolicyTested=false;
    if(job.value("nativeGaussianSampling",false)){
        auto invalid=job;invalid["nativeReflectionBatch"]=false;
        const auto path=scratch/"native-gaussian-policy.json";{std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"native-gaussian-rejected.jsonl")=="trial_native_gaussian_policy","native Gaussian requires independent reflection controls");
        nativeGaussianPolicyTested=true;
    }
    bool nativeReflectionPolicyTested=false;
    if(job.value("nativeReflectionBatch",false)){
        for(const char* key:{"connectedReflections","nativeWaterSampling"}){
            auto invalid=job;invalid[key]=false;
            const auto path=scratch/"native-reflection-policy.json";{std::ofstream out(path);out<<invalid.dump();}
            const auto reason=Load(path,scratch/"native-reflection-rejected.jsonl");
            const char* expected=std::string_view(key)=="connectedReflections"?"trial_alpha_history_policy":"trial_native_reflection_policy";
            Check(reason==expected,("reflection batch policy "+std::string(key)+": "+reason).c_str());
        }
        nativeReflectionPolicyTested=true;
    }
    bool nativeWaterSamplingPolicyTested=false;
    if(job.value("nativeWaterSampling",false)){
        auto invalid=job;invalid["nativeWaterMatchedAudit"]=false;
        const auto path=scratch/"native-water-sampling-policy.json";{std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"native-water-sampling-rejected.jsonl")=="trial_native_water_sampling_policy","native water sampling requires an independent reference");
        nativeWaterSamplingPolicyTested=true;
    }
    if(job.value("nativeWaterMatchedAudit",false)){
        auto invalid=job;invalid["connectedWaterHistory"]=false;
        const auto path=scratch/"matched-water-policy.json";{std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"matched-water-rejected.jsonl")=="trial_water_audit_policy","water audit requires existing owned water history");
        matchedWaterPolicyTested=true;
    }
    for(const auto& water:job.at("programs"))if(water.contains("nativeRasterPixels")){
        for(UINT mode=0;mode<2;++mode){
            auto invalid=job;
            for(auto& row:invalid["programs"])if(row["original"]==water["original"]){
                if(mode==0)row["nativeRasterPixels"].erase(1);
                else row["stage"]=0;
            }
            const auto path=scratch/("water-raster-policy-"+std::to_string(mode)+".json");
            {std::ofstream out(path);out<<invalid.dump();}
            Check(Load(path,scratch/"water-raster-rejected.jsonl")=="trial_native_water_contract","water raster rejects incomplete or wrong-stage shader bank");
        }
        nativeWaterPolicyTested=true;break;
    }
    bool auditPolicyTested=false;
    bool residualPolicyTested=false;UINT createdResidualShaders=0;
    if(job.value("nativeMaterialResidualDepth",false)){
        auto invalid=job;invalid["nativeMaterialSoleWriter"]=false;
        const auto path=scratch/"residual-depth-policy.json";
        {std::ofstream out(path);out<<invalid.dump();}
        Check(Load(path,scratch/"residual-rejected.jsonl")=="trial_material_residual_depth_policy","residual depth requires sole material ownership");
        residualPolicyTested=true;
    }
    if(job.value("nativeScreenShadowAudit",false)){
        for(UINT mode=0;mode<3;++mode){
            auto invalid=job;
            // Test the diagnostic substitution contract even when the active
            // job deliberately excludes that substitution.
            invalid["nativeScreenShadowMaterialControl"]=true;
            invalid["connectedColorFrameLimit"]=2;
            if(mode==0)invalid["nativeScreenShadows"]=false;
            if(mode==1)invalid["nativeScreenShadowAudit"]=false;
            if(mode==2){
                invalid["connectedColorFrameLimit"]=1;
                // Isolate the control's two-frame policy from older histories
                // which independently require an adjacent pair of frames.
                for(auto name:{"connectedVolumetricHistory","connectedAlphaHistory","connectedExposureHistory","connectedWaterHistory"})invalid[name]=false;
            }
            const auto path=scratch/("audit-policy-"+std::to_string(mode)+".json");
            {std::ofstream out(path);out<<invalid.dump();}
            Check(Load(path,scratch/"audit-rejected.jsonl")=="trial_screen_shadow_audit_policy","audit/control cannot silently become production fallback");
        }auditPolicyTested=true;
    }
    // Exercise the production capture entry point too, with exact request and
    // catalog bytes in a scratch directory. Never open or launch the game.
    std::filesystem::copy_file(manifest,scratch/"CompactSceneProbe.request",std::filesystem::copy_options::overwrite_existing);
    for(const auto& pair:std::array<std::pair<const char*,const char*>,2>{{
        {"capture.request","NativePipelineCapture.request"},{"known-programs.json","NativePipelineCapture.known.json"}}})
        std::filesystem::copy_file(manifest.parent_path()/pair.first,scratch/pair.second,std::filesystem::copy_options::overwrite_existing);
    std::filesystem::path captureDirectory;
    {auto capture=std::make_unique<afw_native_execution::Capture>();
        Check(capture->Initialize(scratch),"production capture Initialize");
        Check(capture->Requested()&&!capture->Active(),"initialization waits for observer registration");
        captureDirectory=capture->Directory();}
    std::ifstream execution(captureDirectory/"execution.jsonl");std::string line;std::getline(execution,line);
    const auto header=JSON::parse(line);
    Check(header.at("event")=="header"&&header.at("offscreenCompactSceneTrial")==true,"production capture header");
    Check(header.at("captureTrigger")=="world-menu-cycle-v1","production capture trigger");
    afw_compact_trial::trial.Abort();
    const bool menuSequenceTested=job.value("connectedColorFrameLimit",1u)==4;
    if(menuSequenceTested){
        auto menu=job;menu["connectedColorPhase"]=4;
        if(menu.value("producerContinuationFrames",0u)){
            const auto invalid=scratch/"invalid-menu-continuation.json";{std::ofstream out(invalid);out<<menu.dump();}
            Check(Load(invalid,scratch/"invalid-menu-continuation.jsonl")=="trial_producer_continuation_policy",
                "world continuation cannot silently become a menu sequence");
            menu["producerContinuationFrames"]=0;
            menu["cacheProducerReflection"]=false;
            menu["gpuWorkReplay"]=false;
        }
        const auto path=scratch/"menu-history-sequence.json";{std::ofstream out(path);out<<menu.dump();}
        Check(Load(path,scratch/"menu-history-sequence.jsonl").empty(),"menu uses the same qualified four-frame pipeline");
        {std::ifstream in(scratch/"menu-history-sequence.jsonl");JSON h;in>>h;
            Check(h["connectedColorPhase"]==4&&h["colorSequenceFrameLimit"]==4,"menu sequence phase and quota retained");}
        afw_compact_trial::trial.Abort();
    }
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,
        nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"info");UINT created=0,createdDepthSlices=0,createdWaterRasterShaders=0;JSON counts=JSON::array({0,0,0});
    for(const auto& row:job.at("programs")){
        const UINT stage=row.at("stage");Create(d.Get(),stage,row.at("original"));++created;
        for(const auto& camera:row.at("cameras")){Create(d.Get(),stage,camera);++created;}
        if(row.contains("depthOnly")){Create(d.Get(),stage,row.at("depthOnly"));++createdDepthSlices;}
        for(const auto& shader:row.value("residualDepthCameras",JSON::array())){Create(d.Get(),stage,shader);++createdResidualShaders;}
        for(const auto& shader:row.value("nativeRasterPixels",JSON::array())){Create(d.Get(),stage,shader);++createdWaterRasterShaders;}
        counts[stage]=counts[stage].get<UINT>()+1;
    }
    UINT createdShadowShaders=0;
    for(const auto& row:job.value("nativeShadowPrograms",JSON::array())){
        Create(d.Get(),row.at("stage"),row.at("original"));++createdShadowShaders;
        for(const auto& camera:row.at("cameras")){Create(d.Get(),row.at("stage"),camera);++createdShadowShaders;}
    }
    UINT createdScreenShadowShaders=0;
    UINT createdNativeMaterialShaders=0;
    for(const auto& row:job.value("nativeMaterialPrograms",JSON::array())){
        Create(d.Get(),1,row.at("original"));Create(d.Get(),1,row.at("depthOnly"));createdNativeMaterialShaders+=2;
    }
    for(const auto& row:job.value("nativeScreenShadowPrograms",JSON::array())){
        Create(d.Get(),2,row.at("original"));++createdScreenShadowShaders;
    }
    UINT createdDeferredCoordinateShaders=0;
    if(job.contains("deferredCoordinateProgram"))for(const auto& camera:job["deferredCoordinateProgram"]["cameras"]){
        Create(d.Get(),2,camera);++createdDeferredCoordinateShaders;
    }
    UINT createdBurleyCoordinateShaders=0;
    if(job.contains("burleyCoordinateProgram"))for(const auto& camera:job["burleyCoordinateProgram"]["cameras"]){
        Create(d.Get(),2,camera);++createdBurleyCoordinateShaders;
    }
    unsigned warnings=0;
    for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<char> data(n);
        auto m=reinterpret_cast<D3D11_MESSAGE*>(data.data());info->GetMessage(i,m,&n);
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<m->pDescription<<'\n';}}
    Check(!warnings,"D3D warnings");
    std::ofstream(report)<<JSON({{"passed",true},{"device",argv[1]},{"debugWarnings",warnings},
        {"manifestSHA256",HashFile(manifest)},{"controlSHA256",HashFile(control)},{"controlRejection",controlReason},
        {"productionTrialInitialized",true},{"productionCaptureInitialized",true},{"menuSequenceTested",menuSequenceTested},{"programs",job.at("programs").size()},
        {"nativeForwardPolicyTested",forwardPolicyTested},{"nativeMaterialBankTested",nativeMaterialBankTested},{"createdNativeMaterialShaders",createdNativeMaterialShaders},
        {"matchedForwardPolicyTested",matchedForwardPolicyTested},
        {"waterRefractionEvidencePolicyTested",waterRefractionEvidencePolicyTested},
        {"waterDetailPolicyTested",waterDetailPolicyTested},
        {"waterColorDisparityPolicyTested",waterColorDisparityPolicyTested},
        {"producerStoragePolicyTested",producerStoragePolicyTested},
        {"submissionObservationPolicyTested",submissionObservationPolicyTested},
        {"producerContinuationPolicyTested",producerContinuationPolicyTested},
        {"reflectionCachePolicyTested",reflectionCachePolicyTested},
        {"gpuWorkReplayPolicyTested",gpuWorkReplayPolicyTested},
        {"producerReadAuditPolicyTested",producerReadAuditPolicyTested},
        {"producerProgramPolicyTested",producerProgramPolicyTested},
        {"matchedWaterPolicyTested",matchedWaterPolicyTested},
        {"deferredCoordinatePolicyTested",deferredCoordinatePolicyTested},{"createdDeferredCoordinateShaders",createdDeferredCoordinateShaders},
        {"burleyCoordinatePolicyTested",burleyCoordinatePolicyTested},{"createdBurleyCoordinateShaders",createdBurleyCoordinateShaders},
        {"historySequencePolicyTested",historySequencePolicyTested},{"alternatingHistoryPolicyTested",alternatingHistoryPolicyTested},
        {"reducedCapturePolicyTested",reducedCapturePolicyTested},{"referenceCapturePolicyTested",referenceCapturePolicyTested},{"finishedWarpPolicyTested",finishedWarpPolicyTested},{"finishedPlayerPolicyTested",finishedPlayerPolicyTested},{"finishedReconstructionPolicyTested",finishedReconstructionPolicyTested},{"finishedUIPolicyTested",finishedUIPolicyTested},{"finishedPairPolicyTested",finishedPairPolicyTested},{"finishedBoundaryPolicyTested",finishedBoundaryPolicyTested},{"submissionPairPolicyTested",submissionPairPolicyTested},{"submissionReferencePolicyTested",submissionReferencePolicyTested},
        {"waterMotionEyePolicyTested",waterMotionEyePolicyTested},{"finishedWaterEvidencePolicyTested",finishedWaterEvidencePolicyTested},{"finishedTransferPolicyTested",finishedTransferPolicyTested},{"backgroundPolicyTested",backgroundPolicyTested},{"submissionHistoryPolicyTested",submissionHistoryPolicyTested},{"submissionDisplayPolicyTested",submissionDisplayPolicyTested},{"nativeLightingPolicyTested",nativeLightingPolicyTested},{"nativeVolumetricPolicyTested",nativeVolumetricPolicyTested},{"nativeHDRPolicyTested",nativeHDRPolicyTested},{"nativeTerminalPolicyTested",nativeTerminalPolicyTested},{"nativeGaussianPolicyTested",nativeGaussianPolicyTested},{"nativeReflectionPolicyTested",nativeReflectionPolicyTested},{"nativeWaterSamplingPolicyTested",nativeWaterSamplingPolicyTested},
        {"connectedColorPhasePolicyTested",true},{"connectedUIPolicyTested",connectedUIPolicyTested},{"connectedShadowPolicyTested",connectedShadowPolicyTested},{"nativeWaterRasterPolicyTested",nativeWaterPolicyTested},{"createdWaterRasterShaders",createdWaterRasterShaders},{"nativeGeometryDepthOwnerPolicyTested",geometryPolicyTested},{"nativeMaterialResidualDepthPolicyTested",residualPolicyTested},{"createdResidualShaders",createdResidualShaders},
        {"nativeMaterialSoleWriterPolicyTested",soleWriterPolicyTested},{"screenShadowAuditPolicyTested",auditPolicyTested},{"createdScreenShadowShaders",createdScreenShadowShaders},{"createdShaders",created},{"createdShadowShaders",createdShadowShaders},{"createdDepthSlices",createdDepthSlices},{"programsByStage",counts},{"nativeExtent",{job.at("width"),job.at("height")}}}).dump(2);
    std::cout<<"production manifest and capture initialized; "<<created<<" shader objects created\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
