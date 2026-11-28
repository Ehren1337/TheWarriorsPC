// Optional diagnostic observer. The unset path does not allocate or lock.
#pragma once
#include <atomic>
#include <cstdint>
#include <exception>
namespace temp_recomp {
template<class Context>struct UniformCallCaptureSink {
 virtual ~UniformCallCaptureSink()=default;
 virtual uint64_t Begin(const Context&,uint8_t*)noexcept=0;
 virtual void End(uint64_t,const Context&,bool)noexcept=0;
};
template<class Context>inline std::atomic<UniformCallCaptureSink<Context>*>uniform_call_capture_sink{nullptr};
template<class Context>class UniformCallCaptureScope {
 UniformCallCaptureSink<Context>*sink_;Context&context_;uint64_t token_=0;int exceptions_=0;
public:
 UniformCallCaptureScope(Context&context,uint8_t*base):sink_(uniform_call_capture_sink<Context>.load(std::memory_order_acquire)),context_(context){if(sink_){exceptions_=std::uncaught_exceptions();token_=sink_->Begin(context,base);}}
 ~UniformCallCaptureScope(){if(token_)sink_->End(token_,context_,std::uncaught_exceptions()==exceptions_);}
 UniformCallCaptureScope(const UniformCallCaptureScope&)=delete;
};
} // namespace temp_recomp
