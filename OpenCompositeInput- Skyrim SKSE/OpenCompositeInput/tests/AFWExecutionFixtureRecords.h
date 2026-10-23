#pragma once
#include <nlohmann/json.hpp>
#include <map>
#include <set>
#include <stdexcept>
// Fixture-only projection. Preserve raw capture files and raw state IDs; each
// command gets its own exact CPU samples for old fixture assertions.
inline std::vector<nlohmann::json> CommandStates(const std::vector<nlohmann::json>& rows){
    using JSON=nlohmann::json;if(rows.empty()||rows.front().value("schema",0)<6)return rows;
    std::map<unsigned,JSON> states;std::vector<JSON> output;
    for(const auto& row:rows){
        if(row["event"]=="state"){states.emplace(row["id"].get<unsigned>(),row);continue;}
        if(row["event"]=="command"){
            auto state=states.at(row["state"].get<unsigned>());std::set<std::pair<std::string,unsigned>> seen;
            for(const auto& sample:row.at("constantSamples")){
                auto stage=sample["stage"].get<std::string>();auto slot=sample["slot"].get<unsigned>();
                if(!seen.emplace(stage,slot).second)throw std::runtime_error("duplicate command constant");
                bool found=false;for(auto& binding:state.at(stage).at("bindings"))if(binding["slot"]==slot&&binding.contains("resource")){
                    for(const char* field:{"resource","firstConstant","constantCount"})if(binding.at(field)!=sample.at(field))throw std::runtime_error("constant binding mismatch");
                    binding["cpuContents"]=sample["cpuContents"];if(sample.contains("cpuSnapshotScope"))binding["cpuSnapshotScope"]=sample["cpuSnapshotScope"];found=true;break;
                }
                if(!found)throw std::runtime_error("unknown command constant binding");
            }
            output.push_back(std::move(state));
        }
        output.push_back(row);
    }return output;
}
