#pragma once
#include "AnimationClip.h"
#include "AnimationEvaluator.h"
#include "AnimationPose.h"
#include "AnimationSpan.h"
#include "RootMotion.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include "app/FrameTime.h"

namespace DXEngine
{
	enum class PlaybackMode
	{
		Once,		//play once
		Loop,		//loop continuosly
		PingPong,	//play forward, then backward
	};

	// Plays clips on one skeleton and hands out the skinning matrices.
	//
	// SetClip cuts to a clip. CrossFadeTo blends into it over some seconds: the clip being left keeps playing while its weight falls,
	// so walk -> idle does not freeze the legs half way through a step. Asking for another fade in the middle of one is fine: the
	// pose on screen at that moment is frozen and becomes the thing faded from, so there is never a visible jump.
	class AnimationController
	{
	public:
		AnimationController(std::shared_ptr<Skeleton> skeleton)
			: m_Skeleton(skeleton)
			, m_CurrentClip(nullptr)
			, m_CurrentTime(0.0f)
			, m_PlaybackSpeed(1.0f)
			, m_IsPlaying(false)
			, m_IsReversed(false)
			, m_Mode(PlaybackMode::Loop)
		{
			if (m_Skeleton) AnimationPose::BindPose(*m_Skeleton, m_BindPose);
		}

		//set The current Clip (a cut: any fade in progress is dropped)
		void SetClip(std::shared_ptr<AnimationClip> clip)
		{
			EndFade();
			m_CurrentClip = clip;
			m_Binding = Bound(clip);
			m_CurrentTime = 0.0f;
			m_IsReversed = false;
			m_Entered = true;
		}

		// Blends from what is playing now into 'clip' over 'seconds', and starts 'clip' at its beginning. With no clip playing yet,
		// no time, or the clip that already plays, there is nothing to blend: a cut (or nothing).
		void CrossFadeTo(std::shared_ptr<AnimationClip> clip, float seconds)
		{
			if (clip == m_CurrentClip)
				return;
			if (!m_CurrentClip || !clip || !(seconds > 0.0f))
			{
				SetClip(clip);
				return;
			}

			if (m_Fading)
			{
				// the picture on screen right now, blended: that is where the next fade starts from
				Pose now;
				EvaluatePose(now);
				m_From = Source();
				m_FromPose = std::move(now);
				m_FromFrozen = true;
			}
			else
			{
				m_From.clip = m_CurrentClip;
				m_From.binding = m_Binding;
				m_From.time = m_CurrentTime;
				m_From.reversed = m_IsReversed;
				m_FromFrozen = false;
			}
			m_Fading = true;
			m_FadeDuration = seconds;
			m_FadeElapsed = 0.0f;

			m_CurrentClip = clip;
			m_Binding = Bound(clip);
			m_CurrentTime = 0.0f;
			m_IsReversed = false;
			m_Entered = true;
		}

		// Clips that go somewhere stay at their place in the pictures from now on (RootMotion.h). Null: as they were made.
		void SetRootMotion(std::shared_ptr<RootMotionPaths> paths) { m_Paths = std::move(paths); }

		// What the last Update played (nothing when it moved nothing on): the clip whose events count (AnimationEvents.h: of two
		// that are blended the new one), and all that were seen.
		const std::vector<AnimationPlayed>& Heard() const { return m_Heard; }
		const std::vector<AnimationPlayed>& Moved() const { return m_Moved; }

		// Jumps to 'seconds' (clamped to the clip). Used when something scrubs the animation.
		void SetTime(float seconds)
		{
			const float duration = m_CurrentClip ? m_CurrentClip->GetDurationSeconds() : 0.0f;
			m_CurrentTime = duration > 0.0f ? std::clamp(seconds, 0.0f, duration) : 0.0f;
			m_Entered = m_CurrentTime <= 0.0f || m_CurrentTime >= duration;      // (at an end: from there it begins)
		}

		//playback controls
		void Play()
		{
			m_IsPlaying = true;
		}

		void Pause()
		{
			m_IsPlaying = false;
		}

		void Stop()
		{
			m_IsPlaying = false;
			m_CurrentTime = 0.0f;
			m_IsReversed = false;
			EndFade();
		}

		void Reset()
		{
			m_CurrentTime = 0.0f;
			m_IsReversed = false;
		}

		//update Animation (calls Every frame)
		void Update(float deltatime)
		{
			m_Heard.clear();
			m_Moved.clear();
			if (!m_IsPlaying || !m_CurrentClip)
				return;

			const bool moves = deltatime > 0.0f && m_PlaybackSpeed != 0.0f;
			AnimationPlayed now{ m_CurrentClip }, left;
			now.span = Advance(m_CurrentClip.get(), m_CurrentTime, m_IsReversed, deltatime, &m_IsPlaying);
			now.span.entered = m_Entered;
			if (moves)
			{
				m_Entered = false;
				m_Heard.push_back(now);
			}

			if (m_Fading)
			{
				if (!m_FromFrozen && m_From.clip)       // the clip being left plays on, by the same rules
				{
					bool ignored = true;
					left.clip = m_From.clip;
					left.span = Advance(m_From.clip.get(), m_From.time, m_From.reversed, deltatime, &ignored);
				}
				m_FadeElapsed += deltatime;             // in real time: a fade lasts as long as asked whatever the playback speed
				// done, or the new clip is a 'Once' that has already ended (nothing would ever advance the fade again): settle
				if (m_FadeElapsed >= m_FadeDuration || !m_IsPlaying)
					EndFade();
			}
			if (moves)
			{
				now.weight = m_Fading ? FadeWeight() : 1.0f;
				left.weight = 1.0f - now.weight;
				m_Moved.push_back(std::move(now));
				if (left.clip && left.weight > 0.0f) m_Moved.push_back(std::move(left));
			}
		}

		//Get Current Bone Matrices for Rendering
		const std::vector<DirectX::XMFLOAT4X4>& GetBoneMatrices()
		{
			if (m_CurrentClip && m_Skeleton)
			{
				EvaluatePose(m_Pose);
				AnimationPose::ToSkinMatrices(*m_Skeleton, m_Pose, m_BoneMatrices);
			}
			return m_BoneMatrices;
		}

		// The local pose on screen now (a blend while fading): what layers, IK or a state machine would build on.
		void EvaluatePose(Pose& out)
		{
			if (!m_CurrentClip)
			{
				out = m_BindPose;
				return;
			}
			AnimationPose::Sample(*m_CurrentClip, m_Binding, m_BindPose, m_CurrentTime, out);
			StayAtItsPlace(m_CurrentClip, m_CurrentTime, out);
			if (!m_Fading)
				return;

			if (m_FromFrozen)
				AnimationPose::Blend(m_FromPose, out, FadeWeight(), out);
			else if (m_From.clip)
			{
				AnimationPose::Sample(*m_From.clip, m_From.binding, m_BindPose, m_From.time, m_Scratch);
				StayAtItsPlace(m_From.clip, m_From.time, m_Scratch);
				AnimationPose::Blend(m_Scratch, out, FadeWeight(), out);
			}
		}

		// Settings
		void SetPlaybackSpeed(float speed) { m_PlaybackSpeed = speed; }
		float GetPlaybackSpeed() const { return m_PlaybackSpeed; }

		void SetPlaybackMode(PlaybackMode mode) { m_Mode = mode; }
		PlaybackMode GetPlaybackMode() const { return m_Mode; }

		// State queries
		bool IsPlaying() const { return m_IsPlaying; }
		float GetCurrentTime() const { return m_CurrentTime; }
		float GetNormalizedTime() const
		{
			const float duration = m_CurrentClip ? m_CurrentClip->GetDurationSeconds() : 0.0f;
			return duration > 0.0f ? m_CurrentTime / duration : 0.0f;
		}

		bool IsFading() const { return m_Fading; }
		// 0 at the start of a fade, 1 at its end (0 when none is running)
		float GetFadeProgress() const { return m_Fading && m_FadeDuration > 0.0f ? std::clamp(m_FadeElapsed / m_FadeDuration, 0.0f, 1.0f) : 0.0f; }

		const std::shared_ptr<AnimationClip>& GetCurrentClip() const { return m_CurrentClip; }
		const std::shared_ptr<Skeleton>& GetSkeleton() const { return m_Skeleton; }

	private:
		// the clip a fade leaves: its own time, and its tracks matched to the skeleton
		struct Source
		{
			std::shared_ptr<AnimationClip> clip;
			AnimationPose::ClipBinding binding;
			float time = 0.0f;
			bool reversed = false;
		};

		AnimationPose::ClipBinding Bound(const std::shared_ptr<AnimationClip>& clip) const
		{
			return (clip && m_Skeleton) ? AnimationPose::Bind(*clip, *m_Skeleton) : AnimationPose::ClipBinding();
		}

		void StayAtItsPlace(const std::shared_ptr<AnimationClip>& clip, float time, Pose& pose) const
		{
			const float duration = clip->GetDurationSeconds();
			if (m_Paths && duration > 0.0f) m_Paths->TakeOut(clip, time / duration, pose);
		}

		float FadeWeight() const { return AnimationPose::SmoothStep(GetFadeProgress()); }

		void EndFade()
		{
			m_Fading = false;
			m_FromFrozen = false;
			m_FadeElapsed = 0.0f;
			m_From = Source();
			m_FromPose.bones.clear();
		}

		// One clip's time, moved on by 'deltatime' under the playback mode. 'playing' goes false when a Once clip ends. Gives what
		// was played of it.
		AnimationSpan Advance(const AnimationClip* clip, float& time, bool& reversed, float deltatime, bool* playing) const
		{
			float direction = reversed ? -1.0f : 1.0f;
			AnimationSpan span;
			span.backwards = direction * m_PlaybackSpeed < 0.0f;
			const float before = time;
			time += deltatime * m_PlaybackSpeed * direction;

			float duration = clip->GetDurationSeconds();   // seconds, like the time (GetDuration() is in ticks)
			if (!(duration > 0.0f))                       // a clip with no length has nothing to play (fmod by 0 is NaN)
			{
				time = 0.0f;
				return span;
			}
			if (m_Mode == PlaybackMode::Loop)
				span.rounds = static_cast<int>((std::min)(time >= duration ? std::floor(time / duration) : time < 0.0f ? std::ceil(-time / duration) : 0.0f, 1000.0f));

			//Handle Different playback modes
			switch (m_Mode)
			{
			case PlaybackMode::Once:
				if (time >= duration)
				{
					time = duration;
					*playing = false;
				}
				else if(time < 0.0f)
				{
					time = 0.0f;
					*playing = false;
				}
				break;
			case PlaybackMode::Loop:
				if (time >= duration)
				{
					time = fmod(time, duration);
				}
				else if (time < 0.0f)
				{
					time = duration + fmod(time, duration);
				}
				break;
			case PlaybackMode::PingPong:
				if (time >= duration)
				{
					time = duration;
					reversed = true;  // Reverse direction
				}
				else if (time <= 0.0f)
				{
					time = 0.0f;
					reversed = false;  // Forward again
				}
				break;
			}
			span.from = span.InClip(before / duration);      // (its own inverse)
			span.to = span.InClip(time / duration);
			return span;
		}

		std::shared_ptr<Skeleton> m_Skeleton;
		std::shared_ptr<AnimationClip> m_CurrentClip;
		AnimationPose::ClipBinding m_Binding;           // the current clip's tracks, matched to the skeleton once
		Pose m_BindPose;                                // the skeleton at rest: what a bone the clip does not animate keeps

		std::vector<DirectX::XMFLOAT4X4> m_BoneMatrices;
		Pose m_Pose, m_Scratch;                         // kept between frames: no allocation per frame

		std::vector<AnimationPlayed> m_Heard, m_Moved;
		std::shared_ptr<RootMotionPaths> m_Paths;
		bool   m_Entered = true;                        // the clip has not moved on since it was set: what is at its start still comes

		// the fade
		bool   m_Fading = false;
		bool   m_FromFrozen = false;                    // true: leave from a still picture (m_FromPose), false: from a playing clip (m_From)
		Source m_From;
		Pose   m_FromPose;
		float  m_FadeDuration = 0.0f;
		float  m_FadeElapsed = 0.0f;

		float m_CurrentTime;
		float m_PlaybackSpeed;
		bool m_IsPlaying;
		bool m_IsReversed;
		PlaybackMode m_Mode;
	};
}
