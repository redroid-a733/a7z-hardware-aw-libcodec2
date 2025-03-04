// Copyright 2017 The Abseil Authors.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//      https://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#pragma once

#include <android-base/logging.h>
#include <utils/RefBase.h>
#include <mutex>
#include <functional>
#include <queue>
#include <thread>
#include <vector>

namespace android {

class ThreadPool : public ::android::RefBase {
  public:
    explicit ThreadPool(int maxThread) {
      for (int i = 0; i < maxThread; ++i) {
        mThreads.push_back(std::thread(&ThreadPool::workLoop, this));
      }
      mRunningNum = 0;
    }

    ThreadPool(const ThreadPool &) = delete;
    ThreadPool &operator=(const ThreadPool &) = delete;

    ~ThreadPool() {
      {
        std::unique_lock<std::mutex> lock(mMutex);
        for (size_t i = 0; i < mThreads.size(); i++) {
          mQueue.push(nullptr);
        }
        lock.unlock();
        mCond.notify_all();
      }

      for (auto &t : mThreads) {
        t.join();
      }
    }

    // schedule a function to be run on a ThreadPool thread immediately.
    void schedule(std::function<void()> func) {
      std::unique_lock<std::mutex> lock(mMutex);
      mQueue.push(std::move(func));
      lock.unlock();
      mCond.notify_one();
    }

    void waitForAll() {
      LOG(DEBUG) << "waitForAll";
      std::unique_lock<std::mutex> lock(mMutex);
      mRunningCond.wait(lock, [this] { return mRunningNum == 0 && mQueue.empty(); });
      lock.unlock();
      LOG(DEBUG) << "waitForAll done";
    }
  private:
    void workLoop() {
      while (true) {
        std::function<void()> func;
        {
          std::unique_lock<std::mutex> lock(mMutex);
          mCond.wait(lock, [this] { return !mQueue.empty(); });
          func = std::move(mQueue.front());
          mQueue.pop();
          mRunningNum++;
          lock.unlock();
        }
        if (func == nullptr) {
          break;
        }

        func();

        {
          std::unique_lock<std::mutex> lock(mMutex);
          mRunningNum--;
          lock.unlock();
          mRunningCond.notify_all();
        }
      }
    }

    std::mutex mMutex;
    std::condition_variable mCond;
    std::queue<std::function<void()>> mQueue;
    std::vector<std::thread> mThreads;
    int mRunningNum;
    std::condition_variable mRunningCond;
};

} // namespace android
