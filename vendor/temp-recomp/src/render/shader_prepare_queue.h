// Bounded CPU shader preparation. No GPU device, guest pointers, image buffers
// or disk format. The compiler callback owns all inputs/results across threads.
#pragma once
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
namespace temp_recomp {
struct ShaderPrepareResult {
    bool valid=false,compiled=false,has_diagnostics=false;
    int32_t status=0;
    std::vector<uint8_t> code,errors;
    size_t Bytes()const{return code.capacity()+errors.capacity();}
};
struct ShaderPrepareStats {
    uint64_t accepted=0,duplicates=0,rejected=0,evicted=0,finished=0,used=0,waited=0,unavailable=0;
    size_t source_bytes=0,result_bytes=0,peak_source_bytes=0,peak_result_bytes=0;
};
template<class Result>
class BasicShaderPrepareQueue {
public:
    static constexpr size_t kEntries=16,kSourceBudget=256*1024,kResultBudget=512*1024,kResultLimit=256*1024,kSourceLimit=64*1024;
    static constexpr unsigned kWorkers=2;
    using Compiler=std::function<Result(const std::string&,const std::string&,const std::string&)>;
    // A positive idle timeout selects one lazy worker. Ready results stay in
    // the bounded queue when that worker exits and can still be consumed.
    explicit BasicShaderPrepareQueue(Compiler compiler, std::chrono::milliseconds idle_timeout = {})
        :compile_(std::move(compiler)),idle_timeout_(idle_timeout) {
        if (idle_timeout_.count() > 0) return;
        try {workers_.reserve(kWorkers);for(unsigned i=0;i<kWorkers;++i)workers_.emplace_back([this]{Worker();});}
        catch(...) {Stop();throw;}
    }
    ~BasicShaderPrepareQueue(){Stop();}
    BasicShaderPrepareQueue(const BasicShaderPrepareQueue&)=delete;
    BasicShaderPrepareQueue&operator=(const BasicShaderPrepareQueue&)=delete;
    bool Offer(std::string source,std::string entry,std::string profile) {
        if(source.empty()||source.size()>kSourceLimit||entry.empty()||entry.size()>32||profile.empty()||profile.size()>32)return false;
        auto job=std::make_shared<Job>();job->source=std::move(source);job->entry=std::move(entry);job->profile=std::move(profile);
        const bool lazy = idle_timeout_.count() > 0;
        std::unique_lock lifecycle(lifecycle_,std::defer_lock);
        // Speculation can yield while another producer restarts the worker or
        // shutdown joins it. The renderer still has the exact fallback.
        if (lazy && !lifecycle.try_lock()) return false;
        std::unique_lock lock(m_);
        if(stop_)return false;
        if(Find(job->source,job->entry,job->profile)){++stats_.duplicates;return true;}
        const size_t charge=job->SourceBytes();
        while(jobs_.size()>=kEntries||charge>kSourceBudget-stats_.source_bytes)if(!Evict()){++stats_.rejected;return false;}
        if (lazy) StartIdleWorker(lock);
        jobs_.push_back(job);stats_.source_bytes+=charge;++stats_.accepted;
        stats_.peak_source_bytes=std::max(stats_.peak_source_bytes,stats_.source_bytes);
        if (lazy) cv_.notify_all();
        else cv_.notify_one();
        return true;
    }
    // A miss leaves normal synchronous compilation available. A hit waits for
    // this exact source/entry/profile, never substitutes a guessed shader.
    bool Take(const std::string&source,const std::string&entry,const std::string&profile,Result&out,bool ready_only=false) {
        std::unique_lock lock(m_);auto job=Find(source,entry,profile);
        if(!job||job->claimed||stop_||(ready_only&&job->state!=Ready))return false;
        job->claimed=true;
        if(job->state==Queued){auto at=std::find(jobs_.begin(),jobs_.end(),job);std::rotate(jobs_.begin(),at,at+1);}
        if(job->state==Queued||job->state==Working)++stats_.waited;
        cv_.wait(lock,[&]{return job->state==Ready||job->state==Unavailable;});
        bool valid=job->state==Ready&&job->result.valid;
        if(valid)++stats_.used;
        Remove(job);if(valid)out=std::move(job->result);return valid;
    }
    // Let an exact demand compile proceed while the single lazy worker is
    // compiling another shader. The claim also suppresses repeated offers
    // until the renderer finishes with this source.
    template<class Compile>
    bool CompileQueuedForDemand(const std::string& source, const std::string& entry,
                                const std::string& profile, Compile&& compile) {
        if (idle_timeout_.count() <= 0) return false;
        std::unique_lock lock(m_);
        if (stop_) return false;
        const auto job = Find(source, entry, profile);
        if (!job || job->claimed || job->state != Queued) return false;
        const bool occupied = std::any_of(jobs_.begin(), jobs_.end(),
            [](const auto& pending) { return pending->state == Working; });
        if (!occupied) return false;

        job->claimed = true;
        job->state = Demand;
        lock.unlock();
        struct RetireDemand {
            BasicShaderPrepareQueue& owner;
            const std::shared_ptr<Job>& job;
            ~RetireDemand() {
                std::lock_guard lock(owner.m_);
                owner.Remove(job);
            }
        } retirement{*this, job};
        compile();
        return true;
    }

    // A disk hit can cancel a queued offer. Keep work already running charged
    // against the budget until its compiler has returned.
    void DiscardUnstarted(const std::string&source,const std::string&entry,const std::string&profile) {
        std::lock_guard lock(m_);
        auto job=Find(source,entry,profile);
        if(job&&!job->claimed&&job->state!=Working)Remove(job);
    }
    ShaderPrepareStats Stats()const{std::lock_guard lock(m_);return stats_;}
    void Stop(){
        std::lock_guard stopping(lifecycle_);
        {std::lock_guard lock(m_);stop_=true;for(auto&j:jobs_)if(j->state==Queued)j->state=Unavailable;}
        cv_.notify_all();for(auto&w:workers_)if(w.joinable())w.join();
        std::lock_guard lock(m_);jobs_.clear();stats_.source_bytes=stats_.result_bytes=0;
    }
private:
    enum Stage{Queued,Working,Ready,Unavailable,Demand};
    struct Job {
        std::string source,entry,profile;Stage state=Queued;bool claimed=false;Result result;
        size_t SourceBytes()const{return source.capacity()+entry.capacity()+profile.capacity();}
    };
    Compiler compile_;
    const std::chrono::milliseconds idle_timeout_;
    mutable std::mutex m_;
    std::mutex lifecycle_;
    std::condition_variable cv_;
    bool stop_=false;
    bool idle_worker_exited_=false;
    std::vector<std::thread>workers_;std::vector<std::shared_ptr<Job>>jobs_;ShaderPrepareStats stats_;
    void StartIdleWorker(std::unique_lock<std::mutex>& lock) {
        if (idle_worker_exited_) {
            // Admission and shutdown share lifecycle_. Let readers of ready
            // results proceed during the retiring thread's final cleanup.
            lock.unlock();
            workers_.front().join();
            lock.lock();
            workers_.clear();
            idle_worker_exited_=false;
        }
        if (workers_.empty()) workers_.emplace_back([this]{Worker();});
    }
    std::shared_ptr<Job>Find(const std::string&s,const std::string&e,const std::string&p){
        for(auto&j:jobs_)if(j->source==s&&j->entry==e&&j->profile==p)return j;return{};
    }
    void Remove(const std::shared_ptr<Job>&j){
        auto at=std::find(jobs_.begin(),jobs_.end(),j);if(at==jobs_.end())return;
        stats_.source_bytes-=j->SourceBytes();stats_.result_bytes-=j->result.Bytes();jobs_.erase(at);
    }
    bool Evict(const Job*except=nullptr){
        // Prefer completed speculation; never retire active or claimed inputs.
        for(auto stage:{Ready,Unavailable,Queued})for(auto&j:jobs_)if(j.get()!=except&&!j->claimed&&j->state==stage){auto copy=j;Remove(copy);++stats_.evicted;return true;}
        return false;
    }
    void Worker(){
        for(;;){std::shared_ptr<Job>job;
            {
                std::unique_lock lock(m_);
                const auto has_work = [&]{
                    return stop_ || std::any_of(jobs_.begin(),jobs_.end(),[](const auto& j){return j->state==Queued;});
                };
                if (idle_timeout_.count() <= 0) cv_.wait(lock,has_work);
                else if (!cv_.wait_for(lock,idle_timeout_,has_work)) {
                    idle_worker_exited_=true;
                    return;
                }
                if (stop_) return;
                auto queued = std::find_if(jobs_.begin(),jobs_.end(),[](const auto& j){return j->state==Queued;});
                job=*queued;
                job->state=Working;
            }
            Result result;try{result=compile_(job->source,job->entry,job->profile);}catch(...){result.valid=false;}
            {std::lock_guard lock(m_);++stats_.finished;
             bool retain=!stop_&&result.valid&&result.Bytes()<=kResultLimit;
             while(retain&&result.Bytes()>kResultBudget-stats_.result_bytes)if(!Evict(job.get()))retain=false;
             if(retain){stats_.result_bytes+=result.Bytes();job->result=std::move(result);job->state=Ready;stats_.peak_result_bytes=std::max(stats_.peak_result_bytes,stats_.result_bytes);}
             else{job->state=Unavailable;++stats_.unavailable;}}
            cv_.notify_all();
        }
    }
};
using ShaderPrepareQueue = BasicShaderPrepareQueue<ShaderPrepareResult>;
} // namespace temp_recomp
