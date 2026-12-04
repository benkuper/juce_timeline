/*
  ==============================================================================

    VideoLayer.cpp
    Created: 26 Sep 2026

  ==============================================================================
*/

#include "JuceHeader.h"
#include "VideoLayer.h"
#include "VideoFileHelpers.h"

VideoLayer::VideoLayer(Sequence* _sequence, var params) :
	SequenceLayer(_sequence, "Video"),
	clipManager(this),
	settingPlayState(false)
{
	helpID = "VideoLayer";

	volume = addFloatParameter("Volume", "Volume multiplier for the layer", 1, 0, 10);

	clipManager.hideInEditor = true;
	addChildControllableContainer(&clipManager);
	saveAndLoadRecursiveData = true;

	clipManager.addBaseManagerListener(this);

	moviePlayer.reset(createVideoPlayer());
	overlapPlayer.reset(createVideoPlayer());
	probePlayer.reset(createVideoPlayer());
	moviePlayer->addListener(this);
	overlapPlayer->addListener(this);
	probePlayer->addListener(this);
}

VideoLayer::~VideoLayer()
{
	clearItem();
}

void VideoLayer::clearItem()
{
	settingPlayState = true;

	stopTimer();
	pendingSync = false;

	if (moviePlayer != nullptr)
	{
		moviePlayer->stop();
		moviePlayer->unload();
	}
	if (overlapPlayer != nullptr)
	{
		overlapPlayer->stop();
		overlapPlayer->unload();
	}
	if (probePlayer != nullptr)
	{
		probePlayer->stop();
		probePlayer->unload();
	}
	loadedClip = nullptr;
	loadedOverlapClip = nullptr;
	pendingLoadClip = nullptr;
	pendingOverlapLoadClip = nullptr;
	pendingProbeClip = nullptr;
	probeNeedsPoster = false;
	probePosterWaitTicks = 0;

	settingPlayState = false;

	BaseItem::clearItem();
	clipManager.clear();
	SequenceLayer::clearItem();
}

VideoPlayerEngine* VideoLayer::createVideoPlayer()
{
	return new NullVideoPlayer();
}

VideoLayerClip* VideoLayer::createVideoClip()
{
	return new VideoLayerClip();
}

float VideoLayer::getLocalTime()
{
	if (currentClip == nullptr || currentClip.wasObjectDeleted()) return 0;

	return getLocalTimeForClip(currentClip);
}

float VideoLayer::getLocalTimeForClip(VideoLayerClip* clip) const
{
	if (clip == nullptr || sequence == nullptr) return 0.0f;
	return clip->clipStartOffset->floatValue() + (sequence->currentTime->floatValue() - clip->time->floatValue());
}

float VideoLayer::getClipFadeFactor(VideoLayerClip* clip) const
{
	if (clip == nullptr || sequence == nullptr) return 0.0f;

	const double now = sequence->currentTime->doubleValue();
	float factor = clip->getManualFadeFactor(now);
	const int index = clipManager.items.indexOf(clip);

	if (index > 0)
	{
		VideoLayerClip* previous = dynamic_cast<VideoLayerClip*>(clipManager.items[index - 1]);
		if (previous != nullptr && previous->enabled->boolValue() && previous->getEndTime() > clip->time->doubleValue())
		{
			const double overlap = juce::jmin(previous->getEndTime(), clip->getEndTime()) - clip->time->doubleValue();
			if (overlap > 0.0 && now < clip->time->doubleValue() + overlap)
			{
				const float f = juce::jlimit(0.0f, 1.0f, (float) ((now - clip->time->doubleValue()) / overlap));
				factor *= f * f;
			}
		}
	}

	if (index >= 0 && index + 1 < clipManager.items.size())
	{
		VideoLayerClip* next = dynamic_cast<VideoLayerClip*>(clipManager.items[index + 1]);
		if (next != nullptr && next->enabled->boolValue() && clip->getEndTime() > next->time->doubleValue())
		{
			const double overlapEnd = juce::jmin(clip->getEndTime(), next->getEndTime());
			const double overlap = overlapEnd - next->time->doubleValue();
			if (overlap > 0.0 && now >= next->time->doubleValue())
			{
				const float f = juce::jlimit(0.0f, 1.0f, (float) ((overlapEnd - now) / overlap));
				factor *= f * f;
			}
		}
	}

	return juce::jlimit(0.0f, 1.0f, factor);
}

float VideoLayer::getVolumeFactor()
{
	float factor = volume->floatValue();

	if (currentClip != nullptr && !currentClip.wasObjectDeleted())
		factor *= currentClip->volume->floatValue() * getClipFadeFactor(currentClip);

	return factor;
}

void VideoLayer::applyVolumeToPlayer()
{
	if (moviePlayer == nullptr) return;

	// Change detection keeps engine calls out of the per-position sync storm.
	const float f = getVolumeFactor();
	if (fabsf(f - lastAppliedVolume) >= 0.0005f)
	{
		lastAppliedVolume = f;
		moviePlayer->setVolume(f);
	}

	if (overlapPlayer != nullptr && overlapClip != nullptr && !overlapClip.wasObjectDeleted())
	{
		const float overlapVolume = volume->floatValue() * overlapClip->volume->floatValue() * getClipFadeFactor(overlapClip);
		if (fabsf(overlapVolume - lastAppliedOverlapVolume) >= 0.0005f)
		{
			lastAppliedOverlapVolume = overlapVolume;
			overlapPlayer->setVolume(overlapVolume);
		}
	}
}

void VideoLayer::setVolume(float value)
{
	volume->setValue(value);
	applyVolumeToPlayer();
}

void VideoLayer::updateCurrentClip()
{
	Array<LayerBlock*> active = clipManager.getBlocksAtTime(sequence->currentTime->doubleValue(), false);
	VideoLayerClip* target = active.size() > 0 ? dynamic_cast<VideoLayerClip*>(active[0]) : nullptr;
	VideoLayerClip* overlapTarget = active.size() > 1 ? dynamic_cast<VideoLayerClip*>(active[1]) : nullptr;

	VideoLayerClip* oldCurrent = currentClip.get();
	VideoLayerClip* oldOverlap = overlapClip.get();
	currentClip = target;
	overlapClip = overlapTarget;

	if (oldCurrent != nullptr && oldCurrent != target && oldCurrent != overlapTarget) oldCurrent->isActive->setValue(false);
	if (oldOverlap != nullptr && oldOverlap != target && oldOverlap != overlapTarget) oldOverlap->isActive->setValue(false);
	if (target != nullptr) target->isActive->setValue(true);
	if (overlapTarget != nullptr) overlapTarget->isActive->setValue(true);
}

void VideoLayer::loadCurrentClip()
{
	if (currentClip == nullptr || currentClip.wasObjectDeleted()) return;
	if (moviePlayer == nullptr) return;

#if JUCE_WINDOWS
	if (currentClip->filePath->stringValue().startsWithChar('/')) return;
#endif

	String path = currentClip->filePath->stringValue();

	if (path.isEmpty())
	{
		moviePlayer->unload();
		loadedClip = nullptr;
		pendingLoadClip = nullptr;
		return;
	}

	if (loadedClip == currentClip
		&& moviePlayer->isFileLoaded()
		&& moviePlayer->getFilePath() == path) return;

	if (pendingLoadClip == currentClip && moviePlayer->getFilePath() == path) return;
	if (lastLoadFailed && lastLoadFailedPath == path) return;

	// Adjacent clips may use the same file after a splice. Keep the decoder and
	// let the player report the new clip as loaded without a black frame.
	if (moviePlayer->isFileLoaded() && moviePlayer->getFilePath() != path)
		moviePlayer->unload();
	loadedClip = nullptr;
	pendingLoadClip = currentClip;
	// Open (or re-aim) at the clip media in-point so trimmed snippets do not
	// flash / hold source frame 0 before an async seek lands.
	const double startTime = (double) getLocalTimeForClip(currentClip.get());
	if (!moviePlayer->load(path, startTime))
	{
		pendingLoadClip = nullptr;
		lastLoadFailed = true;
		lastLoadFailedPath = path;
		NLOG(niceName, "Could not load video file : " + path);
	}
}

void VideoLayer::applyMediaInfoToClip(VideoLayerClip* clip, double duration)
{
	if (clip == nullptr) return;

	auto applyCoreLength = [clip](float mediaLen)
	{
		mediaLen = juce::jmax(0.1f, mediaLen);
		clip->coreLength->defaultValue = mediaLen;
		// New clips keep the LayerBlock default (10s). Always adopt media length
		// when still at that default or not user-edited; otherwise only clamp up.
		const bool atDefault = !clip->coreLength->isOverriden
			|| std::abs(clip->coreLength->floatValue() - 10.0f) < 0.05f;
		if (atDefault)
			clip->coreLength->setValue(mediaLen);
		else if (clip->coreLength->floatValue() > mediaLen)
			clip->coreLength->setValue(mediaLen);
	};

	if (clip->isStillImage())
	{
		clip->clipDuration = 0;
		constexpr float kDefaultStillLength = 5.0f;
		clip->clipLength->setValue(kDefaultStillLength);
		applyCoreLength(kDefaultStillLength);

		// Instant poster from the image file (no decoder / GL needed).
		const File f(clip->filePath->getAbsolutePath());
		if (f.existsAsFile())
		{
			Image img = ImageFileFormat::loadFrom(f);
			if (img.isValid())
				clip->cacheThumbnail(0.0, img);
		}
	}
	else
	{
		clip->clipDuration = juce::jmax(0.0, duration);
		clip->clipLength->setValue((float) clip->clipDuration);
		const float maxLen = (float) juce::jmax(0.1, clip->clipDuration - clip->clipStartOffset->doubleValue());
		applyCoreLength(maxLen);
	}

	if (sequence != nullptr)
	{
		const double end = clip->time->doubleValue() + (double) clip->getTotalLength();
		if (end > sequence->totalTime->doubleValue() && end > 0.0)
			sequence->totalTime->setUndoableValue(sequence->totalTime->doubleValue(), end);
	}
}

void VideoLayer::startClipMediaProbe(VideoLayerClip* clip)
{
	if (clip == nullptr || probePlayer == nullptr) return;
	const String path = clip->filePath->stringValue();
	if (path.isEmpty()) return;

	if (clip->isStillImage())
	{
		applyMediaInfoToClip(clip, 0);
		pendingProbeClip = nullptr;
		probeNeedsPoster = false;
		return;
	}

	pendingProbeClip = clip;
	probeNeedsPoster = false;
	probePosterWaitTicks = 0;
	if (!probePlayer->load(path))
	{
		pendingProbeClip = nullptr;
		NLOG(niceName, "Could not probe video file : " + path);
	}
}

void VideoLayer::finishProbePoster(VideoLayerClip* clip)
{
	if (clip == nullptr || pendingProbeClip != clip) return;
	probeNeedsPoster = false;
	probePosterWaitTicks = 0;
	pendingProbeClip = nullptr;
	if (probePlayer != nullptr)
		probePlayer->unload();
}

void VideoLayer::generateClipThumbnails(VideoLayerClip*)
{
}

void VideoLayer::playerFileLoaded(VideoPlayerEngine* player)
{
	if (player == probePlayer.get())
	{
		if (pendingProbeClip == nullptr || pendingProbeClip.wasObjectDeleted())
		{
			pendingProbeClip = nullptr;
			probeNeedsPoster = false;
			if (probePlayer != nullptr) probePlayer->unload();
			return;
		}

		VideoLayerClip* clip = pendingProbeClip.get();
		if (player->getFilePath() != clip->filePath->stringValue())
		{
			pendingProbeClip = nullptr;
			probeNeedsPoster = false;
			probePlayer->unload();
			return;
		}

		applyMediaInfoToClip(clip, player->getDuration());
		lastLoadFailed = false;
		lastLoadFailedPath.clear();

		// Headless probe has no frames to show — unload once length is applied.
		probeNeedsPoster = false;
		probePosterWaitTicks = 0;
		pendingProbeClip = nullptr;
		probePlayer->unload();

		generateClipThumbnails(clip);

		markPlaybackDirty();
		return;
	}

	const bool isOverlap = player == overlapPlayer.get();
	WeakReference<VideoLayerClip>& pending = isOverlap ? pendingOverlapLoadClip : pendingLoadClip;
	WeakReference<VideoLayerClip>& loaded = isOverlap ? loadedOverlapClip : loadedClip;
	if (pending == nullptr || pending.wasObjectDeleted()) { pending = nullptr; return; }

	VideoLayerClip* clip = pending.get();
	pending = nullptr;
	if (player->getFilePath() != clip->filePath->stringValue()) return;
	loaded = clip;
	lastLoadFailed = false;
	lastLoadFailedPath.clear();
	applyMediaInfoToClip(clip, player->getDuration());

	// Always force-seek to the clip's media time after load (includes clipStartOffset).
	// loadfile can still land briefly at t=0 even with start=; same-file clip
	// switches must not early-out against a stale cached time-pos.
	const bool activeSlot = !isOverlap && currentClip == clip;
	const bool activeOverlap = isOverlap && overlapClip == clip;
	if (sequence != nullptr && enabled->boolValue() && (activeSlot || activeOverlap))
	{
		const float localTime = getLocalTimeForClip(clip);
		player->setPositionForced(localTime);
		if (sequence->isPlaying->boolValue())
			player->play();
		else if (player->isPlaying())
			player->pause();
	}

	markPlaybackDirty();
}

void VideoLayer::playerFileEnd(VideoPlayerEngine* player)
{
	if (settingPlayState) return;

	if (player == probePlayer.get())
	{
		if (pendingProbeClip != nullptr && !player->isFileLoaded())
		{
			if (!pendingProbeClip.wasObjectDeleted())
				NLOG(niceName, "Could not probe video file : " + pendingProbeClip->filePath->stringValue());
			pendingProbeClip = nullptr;
			probeNeedsPoster = false;
		}
		return;
	}

	const bool isOverlap = player == overlapPlayer.get();
	WeakReference<VideoLayerClip>& pending = isOverlap ? pendingOverlapLoadClip : pendingLoadClip;
	WeakReference<VideoLayerClip>& loaded = isOverlap ? loadedOverlapClip : loadedClip;
	if (pending != nullptr && !player->isFileLoaded())
	{
		if (!pending.wasObjectDeleted())
		{
			lastLoadFailed = true;
			lastLoadFailedPath = pending->filePath->stringValue();
			NLOG(niceName, "Could not load video file : " + lastLoadFailedPath);
		}
		pending = nullptr;
		loaded = nullptr;
		return;
	}
	if (sequence != nullptr && sequence->isPlaying->boolValue() && enabled->boolValue())
	{
		VideoLayerClip* clip = isOverlap ? overlapClip.get() : currentClip.get();
		if (clip != nullptr && getLocalTimeForClip(clip) < clip->clipDuration)
		{
			// Seeks / keep-open transitions can emit spurious EOF. Re-seeking on
			// every one of those creates a play/seek loop that kills NDI audio.
			const juce::uint32 now = juce::Time::getMillisecondCounter();
			if (player->isPlaying()) return;
			if (now - lastResyncTimeMs > 1000)
			{
				lastResyncTimeMs = now;
				needsResync = true;
				markPlaybackDirty();
			}
		}
	}
}

void VideoLayer::syncPlaybackState()
{
	if (moviePlayer == nullptr || overlapPlayer == nullptr || sequence == nullptr) return;
	updateCurrentClip();

	// Decoder ownership is changed only here on the message thread. If the
	// outgoing clip just ended, the secondary slot already contains the incoming
	// clip at the correct position, so promote it without reopening the file.
	if (currentClip != nullptr && !currentClip.wasObjectDeleted()
		&& loadedOverlapClip == currentClip && loadedClip != currentClip)
	{
		std::swap(moviePlayer, overlapPlayer);
		std::swap(loadedClip, loadedOverlapClip);
		std::swap(pendingLoadClip, pendingOverlapLoadClip);
		std::swap(lastAppliedVolume, lastAppliedOverlapVolume);
	}

	if (currentClip == nullptr || currentClip.wasObjectDeleted() || currentClip->filePath->stringValue().isEmpty())
	{
		// Prefetch the next clip while playing through a gap so decoder + AO are
		// already warm at the in-point (cold load on entry hitching for ~2–3s).
		VideoLayerClip* upcoming = nullptr;
		if (sequence->isPlaying->boolValue() && enabled->boolValue())
		{
			if (auto* next = dynamic_cast<VideoLayerClip*>(
					clipManager.getNextBlockAtTime(sequence->currentTime->floatValue())))
			{
				const float until = next->time->floatValue() - sequence->currentTime->floatValue();
				if (until >= 0.0f && until <= 4.0f && next->filePath->stringValue().isNotEmpty())
					upcoming = next;
			}
		}

		if (upcoming != nullptr)
		{
			const String path = upcoming->filePath->stringValue();
			const bool already = (loadedClip == upcoming || pendingLoadClip == upcoming)
				&& moviePlayer->getFilePath() == path
				&& (moviePlayer->isFileLoaded() || pendingLoadClip == upcoming);
			if (!already)
			{
				if (moviePlayer->isFileLoaded() && moviePlayer->getFilePath() != path)
					moviePlayer->unload();
				loadedClip = nullptr;
				pendingLoadClip = upcoming;
				const double inPoint = upcoming->clipStartOffset != nullptr
					? upcoming->clipStartOffset->doubleValue() : 0.0;
				if (!moviePlayer->load(path, inPoint))
					pendingLoadClip = nullptr;
			}
			if (moviePlayer->isPlaying()) moviePlayer->pause();
			if (overlapPlayer->isFileLoaded() || pendingOverlapLoadClip != nullptr)
				overlapPlayer->unload();
			loadedOverlapClip = nullptr;
			pendingOverlapLoadClip = nullptr;
			forceResyncOnPlay = false;
			needsResync = false;
			return;
		}

		moviePlayer->unload();
		overlapPlayer->unload();
		loadedClip = nullptr;
		loadedOverlapClip = nullptr;
		pendingLoadClip = nullptr;
		pendingOverlapLoadClip = nullptr;
		forceResyncOnPlay = false;
		needsResync = false;
		return;
	}

	if (!enabled->boolValue())
	{
		if (moviePlayer->isPlaying()) moviePlayer->stop();
		if (overlapPlayer->isPlaying()) overlapPlayer->stop();
		return;
	}

	loadCurrentClip();
	if (overlapClip != nullptr && !overlapClip.wasObjectDeleted() && overlapClip->filePath->stringValue().isNotEmpty())
		loadOverlapClip();
	else
	{
		if (overlapPlayer->isFileLoaded() || pendingOverlapLoadClip != nullptr) overlapPlayer->unload();
		loadedOverlapClip = nullptr;
		pendingOverlapLoadClip = nullptr;
		lastAppliedOverlapVolume = -1.0f;
	}

	applyVolumeToPlayer();

	auto syncSlot = [this](VideoPlayerEngine* player, VideoLayerClip* clip, bool forceSeek)
	{
		if (player == nullptr || clip == nullptr || !player->isFileLoaded()) return;
		const float localTime = getLocalTimeForClip(clip);
		const double mediaDuration = clip->clipDuration;
		const bool still = clip->isStillImage();

		// Stills are one frame: keep the decoder parked on it for the whole
		// timeline span (length is independent of the artificial media duration).
		if (still)
		{
			if (std::abs(player->getPosition()) > 0.05)
				player->setPosition(0.0f);
			if (sequence->isPlaying->boolValue())
				player->play();
			else if (player->isPlaying())
				player->pause();
			return;
		}

		// Past the real media end (stretched block / EOF): hold the last frame.
		// Calling play() here re-arms pause=0 every tick and spam-logs "play".
		if (mediaDuration > 0.01 && localTime >= mediaDuration - 0.02)
		{
			if (player->isPlaying()) player->pause();
			const double hold = juce::jmax(0.0, mediaDuration - 0.05);
			if (std::abs(player->getPosition() - hold) > 0.1)
				player->setPosition((float) hold);
			return;
		}

		if (sequence->isPlaying->boolValue())
		{
			player->setPlaySpeed(sequence->playSpeed->floatValue());
			const double drift = std::abs((double) localTime - player->getPosition());
			// Clip-relative start (not media time): trimmed fragments have
			// localTime ≈ clipStartOffset at their in-point, which is not ≈0.
			const float clipLocal = sequence->currentTime->floatValue() - clip->time->floatValue();
			const bool nearStart = clipLocal < 0.05f;
			const bool needForce = forceSeek || player->reachedEOF()
				|| (nearStart && !player->isPlaying());
			if (needForce)
			{
				// Loop / scrub / clip in-point after keep-open EOF: always snap.
				// Seek to media time (localTime includes clipStartOffset).
				player->setPosition(localTime);
				player->play();
			}
			else
			{
				// Mid-play hr-seeks hitch A/V harder than a bit of drift. Only
				// correct large skew, and at most once every ~1.5s.
				constexpr double kSoftDriftSec = 0.5;
				constexpr juce::uint32 kSoftSeekCooldownMs = 1500;
				const juce::uint32 now = juce::Time::getMillisecondCounter();
				if (drift > kSoftDriftSec && (now - lastSoftSeekTimeMs) >= kSoftSeekCooldownMs)
				{
					lastSoftSeekTimeMs = now;
					player->setPosition(localTime);
				}
				// Always re-assert pause=0 while the sequence plays (keep-open can
				// leave mpv paused while isPlaying() is still stale-true).
				player->play();
			}
		}
		else
		{
			if (player->isPlaying()) player->pause();
			// While parked, only seek when the playhead actually moved. Re-seeking
			// every sync tick (sequence vs mpv jitter) kept firing hr-seeks and
			// left CoreAudio/decoder cold for the next Play.
			const double parkedDrift = std::abs((double) localTime - player->getPosition());
			if (parkedDrift > 0.1)
				player->setPosition(localTime);
		}
	};

	const bool forceSeek = forceResyncOnPlay || needsResync;
	syncSlot(moviePlayer.get(), currentClip.get(), forceSeek);
	if (overlapClip != nullptr && !overlapClip.wasObjectDeleted())
		syncSlot(overlapPlayer.get(), overlapClip.get(), forceSeek);

	forceResyncOnPlay = false;
	needsResync = false;

	// Poster capture needs an active composition GL surface. If none shows up,
	// drop the probe after a short wait — duration is already applied.
	if (probeNeedsPoster && pendingProbeClip != nullptr && !pendingProbeClip.wasObjectDeleted())
	{
		if (++probePosterWaitTicks > 90)
			finishProbePoster(pendingProbeClip.get());
	}
	else
	{
		probePosterWaitTicks = 0;
	}
}

void VideoLayer::handleAsyncUpdate()
{
	// The throttle coalesces the transport-driven update storm (currentTime ticks
	// at the fps rate). An update that arrives inside the freeze window must never
	// be silently dropped : arm the drain timer to fire exactly when the window
	// opens again (e.g. right after Stop, when nothing else would ever resync).
	const juce::uint32 now = juce::Time::getMillisecondCounter();
	const juce::uint32 sinceLast = now - lastSyncMs;

	if (sinceLast < 33)
	{
		pendingSync = true;
		startTimer((int) (33 - sinceLast + 1));
		return;
	}

	pendingSync = false;
	lastSyncMs = now;
	syncPlaybackState();
}

void VideoLayer::timerCallback()
{
	stopTimer();

	if (!pendingSync) return;

	const juce::uint32 now = juce::Time::getMillisecondCounter();
	const juce::uint32 sinceLast = now - lastSyncMs;

	if (sinceLast < 33)
	{
		startTimer((int) (33 - sinceLast + 1));
		return;
	}

	pendingSync = false;
	lastSyncMs = now;
	syncPlaybackState();
}

void VideoLayer::itemAdded(LayerBlock* clip)
{
	((VideoLayerClip*)clip)->addClipListener(this);

	if (isCurrentlyLoadingData || Engine::mainEngine->isLoadingFile) return;
	updateCurrentClip();
	markPlaybackDirty();
}

void VideoLayer::itemsAdded(Array<LayerBlock*> clips)
{
	for (auto& clip : clips)
	{
		((VideoLayerClip*)clip)->addClipListener(this);

		if (isCurrentlyLoadingData || Engine::mainEngine->isLoadingFile) continue;
	}

	updateCurrentClip();
	markPlaybackDirty();
}

void VideoLayer::itemRemoved(LayerBlock* clip)
{
	((VideoLayerClip*)clip)->removeClipListener(this);

	updateCurrentClip();
	markPlaybackDirty();
}

void VideoLayer::itemsRemoved(Array<LayerBlock*> clips)
{
	for (auto& clip : clips)
	{
		((VideoLayerClip*)clip)->removeClipListener(this);
	}

	updateCurrentClip();
	markPlaybackDirty();
}

void VideoLayer::clipSourceLoaded(VideoLayerClip* clip)
{
	if (isCurrentlyLoadingData || Engine::mainEngine->isLoadingFile)
		return;

	if (clip == nullptr || clip->filePath->stringValue().isEmpty()) return;

	// Probe duration/length immediately (independent of the playhead). Playback
	// load stays playhead-driven via syncPlaybackState / loadCurrentClip.
	startClipMediaProbe(clip);

	if (currentClip == nullptr || currentClip.wasObjectDeleted())
		currentClip = clip;

	if (currentClip == clip)
		loadCurrentClip();

	markPlaybackDirty();
}

void VideoLayer::clipParamChanged(VideoLayerClip* clip)
{
	if (clip == nullptr) return;

	// Moving a clip onto t=0 (or editing in-point) while it stays loaded must
	// force a seek/play recovery — keep-open EOF otherwise looks like "already at 0".
	if (clip == currentClip || clip == overlapClip)
		needsResync = true;

	markPlaybackDirty();
}

void VideoLayer::onContainerParameterChangedInternal(Parameter* p)
{
	SequenceLayer::onContainerParameterChangedInternal(p);

	if (p == volume)
	{
		markPlaybackDirty();
	}
}

void VideoLayer::onControllableStateChanged(Controllable* c)
{
	SequenceLayer::onControllableStateChanged(c);

	if (c == enabled)
	{
		markPlaybackDirty();
	}
}

SequenceLayerPanel* VideoLayer::getPanel()
{
	return new VideoLayerPanel(this);
}

SequenceLayerTimeline* VideoLayer::getTimelineUI()
{
	return new VideoLayerTimeline(this);
}

void VideoLayer::sequenceCurrentTimeChanged(Sequence* s, float, bool)
{
	updateCurrentClip();
	markPlaybackDirty();

	// A manual seek while playing must move the video along as well : without this,
	// syncPlaybackState's early-return path keeps playing the previous position.
	if (s != nullptr && s->isPlaying->boolValue() && s->isSeeking)
	{
		needsResync = true;
	}
}

void VideoLayer::sequenceLooped(Sequence*)
{
	needsResync = true;
	updateCurrentClip();
	// Sync immediately: the async 33ms throttle can clear needsResync on a stale
	// tick, leaving a time-0 clip parked on the last frame after the wrap.
	syncPlaybackState();
}

void VideoLayer::sequencePlayStateChanged(Sequence*)
{
	updateCurrentClip();

	// Instant transport response : drive the player from this message-thread
	// callback so pause and play hit the player immediately, instead of waiting
	// for the throttled async drag.
	if (moviePlayer == nullptr) return;

	if (currentClip == nullptr || currentClip.wasObjectDeleted() || currentClip->filePath->stringValue().isEmpty())
	{
		moviePlayer->unload();
		loadedClip = nullptr;
		pendingLoadClip = nullptr;
		forceResyncOnPlay = false;
		markPlaybackDirty();
		return;
	}

	loadCurrentClip();

	if (sequence->isPlaying->boolValue())
	{
		if (enabled->boolValue())
		{
			const float localTime = getLocalTime();
			const double drift = std::abs((double) localTime - moviePlayer->getPosition());
			const float clipLocal = (currentClip != nullptr && !currentClip.wasObjectDeleted())
				? sequence->currentTime->floatValue() - currentClip->time->floatValue()
				: localTime;
			const bool nearStart = clipLocal < 0.05f;
			// Force seek at clip in-point / EOF so keep-open pause cannot skip recovery.
			forceResyncOnPlay = nearStart || moviePlayer->reachedEOF()
				|| (moviePlayer->isFileLoaded() && !moviePlayer->isPlaying() && nearStart);

			moviePlayer->setPlaySpeed(sequence->playSpeed->floatValue());
			applyVolumeToPlayer();
			if (moviePlayer->isFileLoaded())
			{
				// Match soft mid-play tolerance — avoid an hr-seek on every Play
				// when clocks are only slightly apart.
				if (forceResyncOnPlay || drift > 0.5)
					moviePlayer->setPosition(localTime);
				moviePlayer->play();
			}
		}
	}
	else
	{
		forceResyncOnPlay = false;
		if (moviePlayer->isPlaying()) moviePlayer->pause();
		if (moviePlayer->isFileLoaded())
		{
			const float localTime = getLocalTime();
			if (std::abs((double) localTime - moviePlayer->getPosition()) > 0.1)
				moviePlayer->setPosition(localTime);
		}
	}

	markPlaybackDirty();
}

void VideoLayer::loadOverlapClip()
{
	if (overlapClip == nullptr || overlapClip.wasObjectDeleted() || overlapPlayer == nullptr) return;

#if JUCE_WINDOWS
	if (overlapClip->filePath->stringValue().startsWithChar('/')) return;
#endif

	const String path = overlapClip->filePath->stringValue();
	if (path.isEmpty())
	{
		overlapPlayer->unload();
		loadedOverlapClip = nullptr;
		pendingOverlapLoadClip = nullptr;
		return;
	}

	if (loadedOverlapClip == overlapClip && overlapPlayer->isFileLoaded()
		&& overlapPlayer->getFilePath() == path) return;
	if (pendingOverlapLoadClip == overlapClip && overlapPlayer->getFilePath() == path) return;

	if (overlapPlayer->isFileLoaded() && overlapPlayer->getFilePath() != path)
		overlapPlayer->unload();
	loadedOverlapClip = nullptr;
	pendingOverlapLoadClip = overlapClip;
	const double startTime = (double) getLocalTimeForClip(overlapClip.get());
	if (!overlapPlayer->load(path, startTime))
	{
		pendingOverlapLoadClip = nullptr;
		NLOG(niceName, "Could not load overlapping video file : " + path);
	}
}

bool VideoLayer::paste()
{
	if (!clipManager.addItemsFromClipboard(false).isEmpty()) return true;
	return SequenceLayer::paste();
}
