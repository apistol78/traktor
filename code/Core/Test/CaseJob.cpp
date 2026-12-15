/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include <cmath>
#include "Core/Thread/JobManager.h"
#include "Core/Test/CaseJob.h"

namespace traktor::test
{
	namespace
	{

std::atomic< int32_t > g_job;
std::atomic< int32_t > g_active;
std::atomic< int32_t > g_counts[1000];

void jobTask(int32_t index)
{
	g_active++;
	g_counts[index]++;
	g_job++;
	g_active--;
}

	}

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.test.CaseJob", 0, CaseJob, Case)

void CaseJob::run()
{
	// Fork all jobs.
	{
		g_job = 0;
		g_active = 0;

		Job::task_t jobs[1000];
		for (int32_t i = 0; i < 1000; ++i)
		{
			g_counts[i] = 0;
			jobs[i] = [=](){ jobTask(i); };
		}

		JobManager::getInstance().fork(jobs, sizeof_array(jobs));

		CASE_ASSERT_EQUAL((int32_t)g_active, 0);
		CASE_ASSERT_EQUAL((int32_t)g_job, 1000);

		bool correct = true;
		for (int32_t i = 0; i < 1000; ++i)
			correct &= (g_counts[i] == 1);
		CASE_ASSERT(correct);
	}

	// Add job one by one and then wait.
	{
		g_job = 0;
		g_active = 0;

		for (int32_t i = 0; i < 1000; ++i)
		{
			g_counts[i] = 0;
			JobManager::getInstance().add([=](){ jobTask(i); });
		}

		bool result = JobManager::getInstance().wait();
		CASE_ASSERT(result);

		CASE_ASSERT_EQUAL((int32_t)g_active, 0);
		CASE_ASSERT_EQUAL((int32_t)g_job, 1000);

		bool correct = true;
		for (int32_t i = 0; i < 1000; ++i)
			correct &= (g_counts[i] == 1);
		CASE_ASSERT(correct);
	}

	// Fork from inside jobs, with more jobs than workers.
	{
		JobQueue queue;
		CASE_ASSERT(queue.create(2, Thread::Normal));

		std::atomic< int32_t > done(0);
		for (int32_t i = 0; i < 16; ++i)
			queue.add([&]() {
				Job::task_t tasks[4];
				for (auto& task : tasks)
					task = [&]() {
						done++;
					};
				queue.fork(tasks, sizeof_array(tasks));
			});

		const bool result = queue.wait(10000);
		CASE_ASSERT(result);
		CASE_ASSERT_EQUAL((int32_t)done, 16 * 4);

		queue.destroy();
	}
}

}
