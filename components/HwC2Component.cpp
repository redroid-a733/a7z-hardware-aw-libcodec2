/*
 * Copyright (C) 2021 by Allwinnertech Co. Ltd.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */
//#define LOG_NDEBUG 0
#define LOG_TAG "HwC2Component"
#include "HwC2Component.h"

#include <C2Config.h>
#include <C2Debug.h>
#include <C2PlatformSupport.h>
#include <cutils/properties.h>
#include <inttypes.h>
#include <media/stagefright/foundation/AMessage.h>

#include <list>
#include <memory>
#include <utility>
#include <vector>

#include "C2Log.h"
#include "HwC2Interface.h"

namespace android {

std::unique_ptr<C2Work> HwC2Component::WorkQueue::pop_front() {
  std::unique_ptr<C2Work> work = std::move(mQueue.front().work);
  mQueue.pop_front();
  return work;
}

void HwC2Component::WorkQueue::push_back(std::unique_ptr<C2Work> work) {
  mQueue.push_back({std::move(work), NO_DRAIN});
}

bool HwC2Component::WorkQueue::empty() const { return mQueue.empty(); }

void HwC2Component::WorkQueue::clear() { mQueue.clear(); }

uint32_t HwC2Component::WorkQueue::drainMode() const {
  return mQueue.front().drainMode;
}

void HwC2Component::WorkQueue::markDrain(uint32_t drainMode) {
  mQueue.push_back({nullptr, drainMode});
}

HwC2Component::WorkHandler::WorkHandler() : mRunning(false) {}

void HwC2Component::WorkHandler::setComponent(
    const std::shared_ptr<HwC2Component> &thiz) {
  mThiz = thiz;
}

static void Reply(const sp<AMessage> &msg, int32_t *err = nullptr) {
  sp<AReplyToken> replyId;
  CHECK(msg->senderAwaitsResponse(&replyId));
  sp<AMessage> reply = new AMessage;
  if (err) {
    reply->setInt32("err", *err);
  }
  reply->postReply(replyId);
}

void HwC2Component::WorkHandler::onMessageReceived(const sp<AMessage> &msg) {
  std::shared_ptr<HwC2Component> thiz = mThiz.lock();
  if (!thiz) {
    ALOGD("component not yet set; msg = %s", msg->debugString().c_str());
    sp<AReplyToken> replyId;
    if (msg->senderAwaitsResponse(&replyId)) {
      sp<AMessage> reply = new AMessage;
      reply->setInt32("err", C2_CORRUPTED);
      reply->postReply(replyId);
    }
    return;
  }

  switch (msg->what()) {
    case kWhatProcess: {
      if (mRunning) {
        if (thiz->processQueue()) {
          (new AMessage(kWhatProcess, this))->post();
        }
      } else {
        ALOGV("Ignore process message as we're not running");
      }
      break;
    }
    case kWhatInit: {
      int32_t err = thiz->onInit();
      Reply(msg, &err);
      [[fallthrough]];
    }
    case kWhatStart: {
      thiz->onStart();
      mRunning = true;
      break;
    }
    case kWhatStop: {
      int32_t err = thiz->onStop();
      thiz->mOutputBlockPool.reset();
      Reply(msg, &err);
      break;
    }
    case kWhatReset: {
      thiz->onReset();
      thiz->mOutputBlockPool.reset();
      mRunning = false;
      Reply(msg);
      break;
    }
    case kWhatRelease: {
      ALOGD("msg kWhatRelease");
      int32_t noreply;
      thiz->onRelease();
      thiz->mOutputBlockPool.reset();
      mRunning = false;
      if (!msg->findInt32("noreply", &noreply)) {
        Reply(msg);
      }
      break;
    }
    default: {
      ALOGD("Unrecognized msg: %d", msg->what());
      break;
    }
  }
}

class HwC2Component::BlockingBlockPool : public C2BlockPool {
 public:
  explicit BlockingBlockPool(const std::shared_ptr<C2BlockPool> &base)
      : mBase{base} {}

  local_id_t getLocalId() const override { return mBase->getLocalId(); }

  C2Allocator::id_t getAllocatorId() const override {
    return mBase->getAllocatorId();
  }

  virtual c2_status_t fetchLinearBlock(uint32_t capacity, C2MemoryUsage usage,
                                       std::shared_ptr<C2LinearBlock> *block) {
    c2_status_t status;
    do {
      status = mBase->fetchLinearBlock(capacity, usage, block);
    } while (status == C2_BLOCKING);
    return status;
  }

  virtual c2_status_t fetchCircularBlock(
      uint32_t capacity, C2MemoryUsage usage,
      std::shared_ptr<C2CircularBlock> *block) {
    c2_status_t status;
    do {
      status = mBase->fetchCircularBlock(capacity, usage, block);
    } while (status == C2_BLOCKING);
    return status;
  }

  virtual c2_status_t fetchGraphicBlock(
      uint32_t width, uint32_t height, uint32_t format, C2MemoryUsage usage,
      std::shared_ptr<C2GraphicBlock> *block) {
    c2_status_t status;
    int count = 0;
    do {
      status = mBase->fetchGraphicBlock(width, height, format, usage, block);
      count++;
    } while (status == C2_BLOCKING && count < 10);
    return status;
  }

 private:
  std::shared_ptr<C2BlockPool> mBase;
};

struct DummyReadView : public C2ReadView {
  DummyReadView() : C2ReadView(C2_NO_INIT) {}
};

std::list<std::unique_ptr<C2Work>> vec(std::unique_ptr<C2Work> work) {
  std::list<std::unique_ptr<C2Work>> ret;
  ret.push_back(std::move(work));
  return ret;
}

void HwC2Component::handleWorkCb(std::unique_ptr<C2Work> work) {

  {
    Mutexed<ExecState>::Locked state(mExecState);
    if((work->result==C2_BAD_VALUE) && (state->mState != RELEASED)) {
      ALOGW("comp err, release component!");
      state->mState = RELEASED;
      // We do not need reply here, just send message to notify msg thread to handle it.
      // Because error callback is in work thread, and it will lead to dead lock if release()
      // was called and forever wait work thread to be finished.
      sp<AMessage> msg = new AMessage(WorkHandler::kWhatRelease, mHandler);
      msg->setInt32("noreply", 1);
      msg->post();
    } else {
        std::shared_ptr<C2Component::Listener> listener = state->mListener;
        listener->onWorkDone_nb(shared_from_this(), vec(std::move(work)));
        ALOGV("call back work by handleWorkCb");
    }
  }
}

HwC2Component::HwC2Component(const std::shared_ptr<C2ComponentInterface> &intf)
    : mIntf(intf), mLooper(new ALooper), mHandler(new WorkHandler) {
  mGtsMediaTest = false;
  mLooper->setName(intf->getName().c_str());
  ALOGD("make instance of codec component %s.", intf->getName().c_str());
  mLooper->registerHandler(mHandler);
  mLooper->start(false, false, ANDROID_PRIORITY_VIDEO);
  char value[1024] = {0};
  property_get("vendor.codec2.gts.test", value, "0");
  if (strcmp(value, "1") == 0) {
    ALOGD("it's com.google.android.media.gts!!!");
    mGtsMediaTest = true;
  }
}

HwC2Component::~HwC2Component() {
  mLooper->unregisterHandler(mHandler->id());
  mLooper->stop();
}

c2_status_t HwC2Component::setListener_vb(
    const std::shared_ptr<C2Component::Listener> &listener,
    c2_blocking_t mayBlock) {
  mHandler->setComponent(shared_from_this());

  Mutexed<ExecState>::Locked state(mExecState);
  if (state->mState == RUNNING) {
    if (listener) {
      return C2_BAD_STATE;
    } else if (!mayBlock) {
      return C2_BLOCKING;
    }
  }
  state->mListener = listener;
  return C2_OK;
}

c2_status_t HwC2Component::queue_nb(
    std::list<std::unique_ptr<C2Work>> *const items) {
  {
    Mutexed<ExecState>::Locked state(mExecState);
    if (state->mState != RUNNING) {
      return C2_BAD_STATE;
    }
  }
  bool queueWasEmpty = false;
  {
    Mutexed<WorkQueue>::Locked queue(mWorkQueue);
    queueWasEmpty = queue->empty();
    while (!items->empty()) {
      queue->push_back(std::move(items->front()));
      items->pop_front();
    }
  }

  if (queueWasEmpty) {
    (new AMessage(WorkHandler::kWhatProcess, mHandler))->post();
  }

  // if (mGtsMediaTest) {
  //  ALOGV("Gts Test sleep 5000 ms !");
  //  usleep(5 * 1000);
  //} else {
  // usleep(2 * 1000);
  //}
  return C2_OK;
}

c2_status_t HwC2Component::announce_nb(
    const std::vector<C2WorkOutline> & /*items*/) {
  return C2_OMITTED;
}

c2_status_t HwC2Component::flush_sm(
    flush_mode_t /*flushMode*/,
    std::list<std::unique_ptr<C2Work>> *const flushedWork) {
  {
    Mutexed<ExecState>::Locked state(mExecState);
    if (state->mState != RUNNING) {
      return C2_BAD_STATE;
    }
  }

  {
    Mutexed<WorkQueue>::Locked queue(mWorkQueue);
    queue->incGeneration();
    while (!queue->empty()) {
      std::unique_ptr<C2Work> work = queue->pop_front();
      if (work) {
        flushedWork->push_back(std::move(work));
      }
    }
    ALOGD("processing flush_sm");
    c2_status_t err = onFlush_sm();
    if (err != C2_OK) {
      ALOGW("flush err: %d", err);
      // TODO: error
    } else {
        ALOGD("processing flush_sm end");
    }
  }

  return C2_OK;
}

c2_status_t HwC2Component::drain_nb(drain_mode_t drainMode) {
  if (drainMode == DRAIN_CHAIN) {
    return C2_OMITTED;
  }
  {
    Mutexed<ExecState>::Locked state(mExecState);
    if (state->mState != RUNNING) {
      return C2_BAD_STATE;
    }
  }
  bool queueWasEmpty = false;
  {
    Mutexed<WorkQueue>::Locked queue(mWorkQueue);
    queueWasEmpty = queue->empty();
    queue->markDrain(drainMode);
  }
  if (queueWasEmpty) {
    (new AMessage(WorkHandler::kWhatProcess, mHandler))->post();
  }

  return C2_OK;
}

c2_status_t HwC2Component::start() {
  Mutexed<ExecState>::Locked state(mExecState);
  if (state->mState == RUNNING) {
    return C2_BAD_STATE;
  }
  bool needsInit = (state->mState == UNINITIALIZED);
  state.unlock();
  if (needsInit) {
    sp<AMessage> reply;
    sp<AMessage> msg = new AMessage(WorkHandler::kWhatInit, mHandler);
    msg->postAndAwaitResponse(&reply);
    int32_t err;
    CHECK(reply->findInt32("err", &err));
    if (err != C2_OK) {
      return (c2_status_t)err;
    }
  } else {
    sp<AMessage> msg = new AMessage(WorkHandler::kWhatStart, mHandler);
    msg->post();
  }
  state.lock();
  state->mState = RUNNING;
  return C2_OK;
}

c2_status_t HwC2Component::stop() {
  ALOGV("stop");
  {
    Mutexed<ExecState>::Locked state(mExecState);
    if (state->mState != RUNNING) {
      return C2_BAD_STATE;
    }
    state->mState = STOPPED;
  }
  {
    Mutexed<WorkQueue>::Locked queue(mWorkQueue);
    queue->clear();
  }
  sp<AMessage> reply;
  sp<AMessage> msg = new AMessage(WorkHandler::kWhatStop, mHandler);
  msg->postAndAwaitResponse(&reply);
  int32_t err;
  CHECK(reply->findInt32("err", &err));
  if (err != C2_OK) {
    return (c2_status_t)err;
  }
  return C2_OK;
}

c2_status_t HwC2Component::reset() {
  ALOGV("reset");
  {
    Mutexed<ExecState>::Locked state(mExecState);
    state->mState = UNINITIALIZED;
  }
  {
    Mutexed<WorkQueue>::Locked queue(mWorkQueue);
    queue->clear();
  }
  sp<AMessage> reply;
  sp<AMessage> msg = new AMessage(WorkHandler::kWhatReset, mHandler);
  msg->postAndAwaitResponse(&reply);
  return C2_OK;
}

c2_status_t HwC2Component::release() {
  ALOGD("release");
  {
    Mutexed<ExecState>::Locked state(mExecState);
    if(state->mState == RELEASED) {
      ALOGD("we had already in release state!");
      return C2_OK;
    }
    state->mState = RELEASED;
  }
  sp<AMessage> reply;
  sp<AMessage> msg = new AMessage(WorkHandler::kWhatRelease, mHandler);
  msg->postAndAwaitResponse(&reply);
  return C2_OK;
}

std::shared_ptr<C2ComponentInterface> HwC2Component::intf() { return mIntf; }

bool HwC2Component::processQueue() {
  ALOGV("%s %d", __func__, __LINE__);
  std::unique_ptr<C2Work> work;
  uint64_t generation;
  int32_t drainMode;
  bool isFlushPending = false;
  bool hasQueuedWork = false;
  {
    Mutexed<WorkQueue>::Locked queue(mWorkQueue);
    if (queue->empty()) {
      return false;
    }

    generation = queue->generation();
    drainMode = queue->drainMode();
    isFlushPending = queue->popPendingFlush();
    work = queue->pop_front();
    hasQueuedWork = !queue->empty();
  }

  /*
  if (isFlushPending) {
    ALOGV("processing pending flush");
    c2_status_t err = onFlush_sm();
    if (err != C2_OK) {
      ALOGD("flush err: %d", err);
      // TODO: error
    }
  }
  */

  if (!mOutputBlockPool) {
    c2_status_t err = [this] {
      C2StreamBufferTypeSetting::output outputFormat(0u);
      std::vector<std::unique_ptr<C2Param>> params;
      c2_status_t err = intf()->query_vb(
          {&outputFormat}, {C2PortBlockPoolsTuning::output::PARAM_TYPE},
          C2_DONT_BLOCK, &params);
      if (err != C2_OK && err != C2_BAD_INDEX) {
        ALOGE("query err = %d", err);
        return err;
      }
      C2BlockPool::local_id_t poolId =
          outputFormat.value == C2BufferData::GRAPHIC
              ? C2BlockPool::BASIC_GRAPHIC
              : C2BlockPool::BASIC_LINEAR;
      if (params.size()) {
        C2PortBlockPoolsTuning::output *outputPools =
            C2PortBlockPoolsTuning::output::From(params[0].get());
        if (outputPools && outputPools->flexCount() >= 1) {
          poolId = outputPools->m.values[0];
        }
      }

      std::shared_ptr<C2BlockPool> blockPool;
      err = GetCodec2BlockPool(poolId, shared_from_this(), &blockPool);
      ALOGD("Using output block pool with poolID %" PRIu64 " => got %" PRIu64 " - %d",
            (uint64_t)poolId,
            (uint64_t)(blockPool ? blockPool->getLocalId() : 111000111), err);
      if (err == C2_OK) {
        mOutputBlockPool = std::make_shared<BlockingBlockPool>(blockPool);
      }
      return err;
    }();
    if (err != C2_OK) {
      Mutexed<ExecState>::Locked state(mExecState);
      std::shared_ptr<C2Component::Listener> listener = state->mListener;
      state.unlock();
      listener->onError_nb(shared_from_this(), err);
      return hasQueuedWork;
    }
  }

  {
    std::vector<C2Param *> updates;
    for (const std::unique_ptr<C2Param> &param : work->input.configUpdate) {
      if (param) {
        updates.emplace_back(param.get());
      }
    }
    if (!updates.empty()) {
      std::vector<std::unique_ptr<C2SettingResult>> failures;
      c2_status_t err = intf()->config_vb(updates, C2_MAY_BLOCK, &failures);
      ALOGD("applied %zu configUpdates => %s (%d)", updates.size(),
            asString(err), err);
    }
  }

  ALOGV("start processing frame #%" PRIu64,
        work->input.ordinal.frameIndex.peeku());
  // If input buffer list is not empty, it means we have some input to process
  // on. However, input could be a nullptr buffer. In such case, clear the
  // buffer list before making call to process().
  if (!work->input.buffers.empty() && !work->input.buffers[0]) {
    ALOGD("Encountered nullptr input buffer. Clearing the input buffer");
    work->input.buffers.clear();
  }

  // process work, the work while processing is const
  process(work, mOutputBlockPool);
  ALOGV("processed frame #%" PRIu64, work->input.ordinal.frameIndex.peeku());

  Mutexed<WorkQueue>::Locked queue(mWorkQueue);
  if (queue->generation() != generation) {
    ALOGD("work form old generation: was %" PRIu64 " now %" PRIu64,
          queue->generation(), generation);
    work->result = C2_NOT_FOUND;
    queue.unlock();

    Mutexed<ExecState>::Locked state(mExecState);
    std::shared_ptr<C2Component::Listener> listener = state->mListener;
    state.unlock();
    listener->onWorkDone_nb(shared_from_this(), vec(std::move(work)));
    return hasQueuedWork;
  }
  // To call back work which bas been processed.
  if (work->workletsProcessed != 0u) {
    queue.unlock();
    Mutexed<ExecState>::Locked state(mExecState);
    ALOGV("returning this work");
    std::shared_ptr<C2Component::Listener> listener = state->mListener;
    state.unlock();
    listener->onWorkDone_nb(shared_from_this(), vec(std::move(work)));
  }
  return hasQueuedWork;
}

}  // namespace android
