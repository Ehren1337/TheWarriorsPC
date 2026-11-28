// Optional ordered queue observation. Unset sink adds no lock or allocation.
#pragma once
#include <atomic>
#include <cstdint>
#include <exception>
namespace temp_recomp {
enum class QueueCaptureReason:uint32_t {Frame=1,Upload,Walk,ScratchReset,Presentation,ResourcePublish,ResourceRewind,UniformNative,PreparationPublish,PreparationRewind,PrimitivePublish,PrimitiveRewind,AttributeNative,ImmediateBegin,ImmediateEnd};
struct QueueCaptureSink {
 virtual ~QueueCaptureSink()=default;
 virtual uint64_t BeginQueue(QueueCaptureReason,uint32_t)noexcept=0;
 virtual void EndQueue(uint64_t,bool)noexcept=0;
};
inline std::atomic<QueueCaptureSink*>queue_capture_sink{nullptr};
class QueueCaptureScope {
 QueueCaptureSink*sink_;uint64_t token_=0;int exceptions_=0;
public:
 QueueCaptureScope(QueueCaptureReason reason,uint32_t argument):sink_(queue_capture_sink.load(std::memory_order_acquire)){if(sink_){exceptions_=std::uncaught_exceptions();token_=sink_->BeginQueue(reason,argument);}}
 ~QueueCaptureScope(){if(token_)sink_->EndQueue(token_,std::uncaught_exceptions()==exceptions_);}
 QueueCaptureScope(const QueueCaptureScope&)=delete;
};
} // namespace temp_recomp
