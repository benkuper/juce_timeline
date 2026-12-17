/*
  ==============================================================================

	Sequence.cpp
	Created: 28 Oct 2016 8:13:19pm
	Author:  bkupe

  ==============================================================================
*/

#include "JuceHeader.h"
#include "Sequence.h"
#include "SequencePlaybackClock.h"

Sequence::Sequence() :
	BaseItem("Sequence", true),
	Thread("Sequence"),
	currentManager(nullptr),
	hiResAudioTime(0),
	sampleRate(44100),
	isSeeking(false),
	//timeAtSetTime(0),
	millisAtSetTime(0),
	playbackClockRevision(0),
	targetTime(0),
	isBeingEdited(false),
	sequenceNotifier(10)
{
	isPlaying = addBoolParameter("Is Playing", "Is the sequence playing ?", false);
	isPlaying->setControllableFeedbackOnly(true);
	//isPlaying->isSavable = false;
	//isPlaying->hideInEditor = true;

	playTrigger = addTrigger("Play", "Play the sequence");
	stopTrigger = addTrigger("Stop", "Stops the sequence and set the current time at 0.");
	finishTrigger = addTrigger("Finish", "When the sequence reached naturally its end, and there is no loop");
	finishTrigger->hideInEditor = true;
	pauseTrigger = addTrigger("Pause", "Pause the sequence and keep the current time as is.");
	togglePlayTrigger = addTrigger("TogglePlay", "Toggle between play/pause or play/stop depending on sequence settings");

	float initTotalTime = 30; //default to 30 seconds, may be in general preferences later

	startAtLoad = addBoolParameter("Play at Load", "If selected, the sequence will start playing just after loading the file", false);

	includeCurrentTimeInSave = addBoolParameter("Save Current Time", "If checked, this will save and load the current time in the file. Otherwise the current time will be reset to 0 on file load.", false);

	currentTime = addFloatParameter("Current Time", "Current position in time of this sequence", 0, 0, initTotalTime);
	currentTime->defaultUI = FloatParameter::TIME;
	currentTime->isSavable = false;


	totalTime = addFloatParameter("Total Time", "Total time of this sequence, in seconds", initTotalTime, minSequenceTime);
	totalTime->defaultUI = FloatParameter::TIME;

	playSpeed = addFloatParameter("Play Speed", "Playing speed factor, 1 is normal speed, 2 is double speed and 0.5 is half speed", 1);
	prevSpeed = playSpeed->floatValue();

	fps = addIntParameter("FPS", "Frame Per Second.\nDefines the number of times per seconds the sequence is evaluated, the higher the value is, the more previse the calculation will be.\n \
									This setting also sets how many messages per seconds are sent from layer with automations.", 50, 1, 500);
	loopParam = addBoolParameter("Loop", "Whether the sequence plays again from the start when reached the end while playing", false);

	bpmPreview = addFloatParameter("BPM Preview", "BPM for previewing in the timeline.", 120, 1, 999, false);
	bpmPreview->canBeDisabledByUser = true;
	beatsPerBar = addIntParameter("Beats Per Bar", "Number of beats in a bar. Only for preview in UI", 4, 1, 32, false);

	autoSnap = addBoolParameter("Auto Snap", "If checked, this will automatically snap when moving items", false);

	evaluateOnSeek = addEnumParameter("Evaluate on Seek", "This decides when it should evaluate data (like triggering time triggers) when seeking manually.");
	evaluateOnSeek->addOption("When Playing Only", ONLY_PLAYING)->addOption("When Not Playing", ONLY_NOT_PLAYING)->addOption("Always", ALWAYS)->addOption("Never", NEVER);

	currentTime->unitSteps = fps->intValue();
	totalTime->unitSteps = fps->intValue();

	prevCue = addTrigger("Prev Cue", "Jump to previous cue, if previous cue is less than 1 sec before, jump to the one before that.");
	nextCue = addTrigger("Next Cue", "Jump to the next cue");

	viewStartTime = addFloatParameter("View start time", "Start time of the view", 0, 0, initTotalTime - .01f);
	viewEndTime = addFloatParameter("View end time", "End time of the view", initTotalTime, 0.01f, initTotalTime);
	minViewTime = addFloatParameter("Minimum view range", "Minimum range of the view when zooming", 1.f, 0.1f);
	viewStartTime->defaultUI = FloatParameter::TIME;
	viewEndTime->defaultUI = FloatParameter::TIME;
	minViewTime->defaultUI = FloatParameter::TIME;

	viewFollowTime = addEnumParameter("View follow time", "Center the timeline during playback, cue jumps, or all time changes including manual seeks.");
	viewFollowTime->addOption("Never", static_cast<int>(ViewFollowMode::Never))->addOption("Playing Only", static_cast<int>(ViewFollowMode::PlayingOnly))
		->addOption("Playing and Cues", static_cast<int>(ViewFollowMode::PlayingAndCues))->addOption("Always", static_cast<int>(ViewFollowMode::Always));

	setHasCustomColor(true);
	itemColor->setDefaultValue(BG_COLOR.brighter(.1f));

	layerManager.reset(new SequenceLayerManager(this));
	addChildControllableContainer(layerManager.get());

	cueManager.reset(new TimeCueManager());
	addChildControllableContainer(cueManager.get());
	cueManager->hideInEditor = true;

	listUISize->setValue(30);
	listUISize->isSavable = false;
}

Sequence::~Sequence()
{
	clearItem();
}

void Sequence::clearItem()
{
	BaseItem::clearItem();

	setAudioDeviceManager(nullptr);

	stopThread(500);

	//if(!Engine::mainEngine->isClearing) stopTrigger->trigger();
	if (Engine::mainEngine != nullptr) Engine::mainEngine->removeEngineListener(this);
}

void Sequence::setCurrentTime(double time, bool forceOverPlaying, bool seekMode, TimeChangeKind kind)
{
    TimeChange change {};
    {
        const ScopedLock lock(sequenceTimeLock);
        // The playback thread can still be inside a tick when pause begins.
        // Drop that tick so it cannot move this sequence after the others froze.
        if (getCurrentThreadId() == getThreadId() && !audioClockArmed.load(std::memory_order_relaxed))
            return;
        time = jlimit<double>(0, totalTime->doubleValue(), time);
        if (isPlaying->boolValue() && !forceOverPlaying) return;
        if (kind == TimeChangeKind::Automatic)
            kind = !seekMode && getCurrentThreadId() == getThreadId() ? TimeChangeKind::Playback : TimeChangeKind::Seek;
        const double previousValue = currentTime->doubleValue();
        // Playback ticks preserve the clock anchor; external position changes reset it.
        if (getCurrentThreadId() != getThreadId())
        {
            millisAtSetTime = Time::getMillisecondCounterHiRes();
            ++playbackClockRevision;
        }
        if (seekMode || forceOverPlaying) targetTime = time;
        if (timeIsDrivenByAudio())
        {
            hiResAudioTime = time;
            if (!isPlaying->boolValue() || seekMode || forceOverPlaying) currentTime->setValue(time, true, true);
        }
        else currentTime->setValue(time, true);
        const double nextValue = currentTime->doubleValue();
        // Forced seeks must reach audio listeners even when the displayed time is
        // unchanged (the audio transport may already have advanced independently).
        if (nextValue == previousValue && kind == TimeChangeKind::Playback) return;
        if (kind == TimeChangeKind::Seek || kind == TimeChangeKind::Cue) ++transportRevision;
        const auto mode = evaluateOnSeek->getValueDataAsEnum<EvaluateMode>();
        const bool playing = isPlaying->boolValue();
        change = { previousValue, nextValue, kind, playing,
            mode == ALWAYS || (mode == ONLY_PLAYING && playing) || (mode == ONLY_NOT_PLAYING && !playing), transportRevision.load() };
    }
    // No sequence-owned locks may span consequences: they can clear or remove this sequence.
    WeakReference<ControllableContainer> safeThis(this);
    if (auto* mm = MessageManager::getInstanceWithoutCreating(); mm && !mm->isThisTheMessageThread())
        MessageManager::callAsync([safeThis, change]()
        {
            if (auto* sequence = dynamic_cast<Sequence*>(safeThis.get()); sequence && !sequence->isClearing)
                sequence->deliverTimeChange(change);
        });
    else deliverTimeChange(change);
}
void Sequence::deliverTimeChange(const TimeChange& change)
{
	if (change.revision != transportRevision.load()) return;
	WeakReference<ControllableContainer> safeThis(this);
	const auto* previousPending = pendingTimeChange;
	const bool previousSeeking = isSeeking;
	pendingTimeChange = &change;
	isSeeking = change.kind != TimeChangeKind::Playback;
	currentTime->notifyValueChanged();
	if (safeThis == nullptr) return;
	pendingTimeChange = previousPending;
	isSeeking = previousSeeking;
}

void Sequence::parameterValueChangedWithValue(Parameter* p, const var& value)
{
	if (p != currentTime) { BaseItem::parameterValueChangedWithValue(p, value); return; }
	TimeChange change = pendingTimeChange ? *pendingTimeChange
		: TimeChange { prevTime, (double)value, TimeChangeKind::Seek, isPlaying->boolValue(), false, ++transportRevision };
	const bool internal = pendingTimeChange != nullptr;
	// Consume the metadata once, so a nested direct parameter edit is a fresh seek.
	pendingTimeChange = nullptr;
	if (!internal)
	{
		const ScopedLock lock(sequenceTimeLock);
		// A playback tick may have overwritten the parameter while this external
		// notification was waiting on the message thread. Apply the requested seek.
		currentTime->setValue(change.currentTime, true);
		targetTime = change.currentTime;
		hiResAudioTime = change.currentTime;
		millisAtSetTime = Time::getMillisecondCounterHiRes();
		++playbackClockRevision;
		const auto mode = evaluateOnSeek->getValueDataAsEnum<EvaluateMode>();
		change.evaluateSkippedData = mode == ALWAYS || (mode == ONLY_PLAYING && change.playing)
			|| (mode == ONLY_NOT_PLAYING && !change.playing);
	}
	WeakReference<ControllableContainer> safeThis(this);
	const auto* previous = deliveredTimeChange;
	const bool previousSeeking = isSeeking;
	deliveredTimeChange = &change;
	// All time edits, including generic parameter writes, share the seek state
	// used by media layers and timecode outputs while their listeners run.
	isSeeking = change.kind != TimeChangeKind::Playback;
	BaseItem::parameterValueChangedWithValue(p, value);
	if (safeThis != nullptr)
	{
		if (transportRevision.load() == change.revision) followTimeChange(change);
		deliveredTimeChange = previous;
		isSeeking = previousSeeking;
	}
}

bool Sequence::isFollowingPlayback() const
{
	return isPlaying->boolValue() && viewFollowTime->getValueDataAsEnum<ViewFollowMode>() != ViewFollowMode::Never;
}

void Sequence::followTimeChange(const TimeChange& change)
{
	if (isCurrentlyLoadingData || (Engine::mainEngine && Engine::mainEngine->isLoadingFile)) return;
	const auto mode = viewFollowTime->getValueDataAsEnum<ViewFollowMode>();
	if (mode == ViewFollowMode::Never) return;
	if (mode != ViewFollowMode::Always && !change.playing
		&& !(mode == ViewFollowMode::PlayingAndCues && change.kind == TimeChangeKind::Cue)) return;
	const bool smooth = change.playing && change.kind == TimeChangeKind::Playback;
	const float range = jlimit(jmin(minViewTime->floatValue(), totalTime->floatValue()), totalTime->floatValue(),
		smooth ? followViewRange : viewEndTime->floatValue() - viewStartTime->floatValue());
	followViewRange = range;
	const float start = jlimit(0.f, totalTime->floatValue() - range, static_cast<float>(change.currentTime) - range / 2);
	// Updating the start also changes the end parameter's allowed range.
	// Compute both positions before that can crop the old end value.
	const float nextStart = smooth ? static_cast<float>(viewStartTime->getLerpValueTo(start, .3f)) : start;
	const float nextEnd = smooth ? static_cast<float>(viewEndTime->getLerpValueTo(start + range, .3f)) : start + range;
	viewStartTime->setValue(nextStart);
	viewEndTime->setValue(nextEnd);
}

void Sequence::handleCueAction(TimeCue* cue, TimeCue* originCue)
{
	if (cue == nullptr) return;
	if (!cue->isCurrentlyActive()) return;

	if (originCue == nullptr) originCue = cue;

	TimeCue::CueAction a = cue->cueAction->getValueDataAsEnum<TimeCue::CueAction>();
	switch (a)
	{
	case TimeCue::PAUSE:
	{
		pauseTrigger->trigger();
		prevTime = currentTime->floatValue();
		setCurrentTime(getNextFrameTimeForTime(cue->time->doubleValue()), true, true, TimeChangeKind::Cue);
		return;
	default:
		break;
	}
	break;

	case TimeCue::LOOP_JUMP:
	{
		if (TimeCue* tc = dynamic_cast<TimeCue*>(cue->loopCue->targetContainer.get()))
		{
			if (tc != cue && tc != originCue)
			{
				setCurrentTime(tc->time->floatValue(), true, true, TimeChangeKind::Cue);
				TimeCue::CueAction a = cue->cueAction->getValueDataAsEnum<TimeCue::CueAction>();
				if (a != TimeCue::NOTHING) handleCueAction(tc, originCue);
			}
		}
	}
	break;
	}
}

int Sequence::getFrameForTime(double time, bool forceDirection, bool forcePrev)
{
	const double speed = playSpeed->doubleValue();
	const double f = time * fps->intValue() / (speed != 0.0 ? std::abs(speed) : 1.0);
	return static_cast<int>(forceDirection ? (forcePrev ? std::floor(f) : std::ceil(f)) : std::round(f));
}

double Sequence::getTimeForFrame(double frame)
{
	const double speed = playSpeed->doubleValue();
	return frame * (speed != 0.0 ? std::abs(speed) : 1.0) / fps->intValue();
}

double Sequence::getNextFrameTimeForTime(double time)
{
	return getTimeForFrame(getFrameForTime(time, true, false));
}

double Sequence::getPrevFrameTimeForTime(double time)
{
	return getTimeForFrame(getFrameForTime(time, true, true));
}

void Sequence::setBeingEdited(bool value)
{
	if (isBeingEdited == value) return;
	isBeingEdited = value;
	sequenceListeners.call(&SequenceListener::sequenceEditingStateChanged, this);
	sequenceNotifier.addMessage(new SequenceEvent(SequenceEvent::EDITING_STATE_CHANGED, this));
}

void Sequence::selectAllItemsBetween(float start, float end)
{
	Array<Inspectable*> selection;
	for (auto& l : layerManager->items) selection.addArray(l->selectAllItemsBetween(start, end));
	InspectableSelectionManager::mainSelectionManager->selectInspectables(selection);
}

void Sequence::removeAllItemsBetween(float start, float end)
{
	Array<UndoableAction*> actions;
	for (auto& l : layerManager->items)  actions.addArray(l->getRemoveAllItemsBetween(start, end));
	UndoMaster::getInstance()->performActions("Remove items between timespan", actions);
}

void Sequence::removeTimespan(float start, float end)
{
	Array<UndoableAction*> actions;
	for (auto& l : layerManager->items)  actions.addArray(l->getRemoveTimespan(start, end));
	actions.addArray(cueManager->getRemoveTimespan(start, end));
	actions.add(totalTime->setUndoableValue(totalTime->floatValue(), totalTime->floatValue() - (end - start), true));
	UndoMaster::getInstance()->performActions("Remove timespan", actions);
}

void Sequence::insertTimespan(float start, float length)
{
	Array<UndoableAction*> actions;
	actions.add(totalTime->setUndoableValue(totalTime->floatValue(), totalTime->floatValue() + length, true));
	for (auto& l : layerManager->items)  actions.addArray(l->getInsertTimespan(start, length));
	actions.addArray(cueManager->getInsertTimespan(start, length));
	UndoMaster::getInstance()->performActions("Insert timespan", actions);
}

void Sequence::getSnapTimes(Array<float>* arrayToFill, float start, float end, const Array<float>& excludeValues)
{
	if (end == -1) end = totalTime->floatValue();

	for (auto& i : layerManager->items) i->getSnapTimes(arrayToFill);

	cueManager->getSnapTimes(arrayToFill);
	arrayToFill->addIfNotAlreadyThere(currentTime->floatValue());

	if (bpmPreview->enabled)
	{
		float step = 60.0 / bpmPreview->floatValue();
		for (float i = start; i < end; i += step) arrayToFill->addIfNotAlreadyThere(i);
	}

	arrayToFill->removeValuesIn(excludeValues);
	if (start > 0 || end < totalTime->floatValue()) arrayToFill->removeIf([start, end](float v) {return v >= start && v <= end; });
}

float Sequence::getClosestSnapTimeFor(Array<float> snapTimes, float time)
{
	float result = time;
	float diff = INT32_MAX;
	for (auto& t : snapTimes)
	{
		float d = fabsf(time - t);
		if (d < diff)
		{
			diff = d;
			result = t;
		}
	}
	return result;
}

bool Sequence::paste()
{
	Array<SequenceLayer*> p = layerManager->addItemsFromClipboard(false);
	if (p.isEmpty()) return BaseItem::paste();
	return true;
}

void Sequence::setAudioDeviceManager(AudioDeviceManager* manager)
{
	if (currentManager == manager) return;

	if (currentManager != nullptr) currentManager->removeAudioCallback(this);

	currentManager = manager;

	if (currentManager != nullptr) currentManager->addAudioCallback(this);


	//resync values between audio/non-audio driving variables
	hiResAudioTime = (double)currentTime->floatValue();

	sequenceListeners.call(&SequenceListener::sequenceMasterAudioModuleChanged, this);
}

void Sequence::updateSampleRate()
{
	AudioDeviceManager::AudioDeviceSetup s;
	if (currentManager != nullptr) currentManager->getAudioDeviceSetup(s);
	if (s.sampleRate != 0) sampleRate = s.sampleRate;
}

bool Sequence::timeIsDrivenByAudio()
{
	return currentManager != nullptr;
}

var Sequence::getJSONData(bool includeNonOverriden)
{
	var data = BaseItem::getJSONData(includeNonOverriden);
	var layerData = layerManager->getJSONData();
	if (!layerData.isVoid()) data.getDynamicObject()->setProperty(layerManager->shortName, layerData);
	var cueData = cueManager->getJSONData();
	if (!cueData.isVoid()) data.getDynamicObject()->setProperty(cueManager->shortName, cueData);
	if (isBeingEdited) data.getDynamicObject()->setProperty("editing", true);
	return data;
}

void Sequence::loadJSONDataInternal(var data)
{
	// Earlier projects stored this option as a boolean under the same address.
	if (auto* parameters = data.getProperty("parameters", var()).getArray())
		for (auto& parameter : *parameters)
			if (parameter.getProperty("controlAddress", "").toString() == "/viewFollowTime"
				&& parameter["value"].isBool())
			{
				// The container has already loaded the generic parameters before
				// calling this hook, so apply the migrated value explicitly.
				viewFollowTime->setValue((bool)parameter["value"] ? "Playing Only" : "Never");
			}
	// The container skips parameters marked non-savable before loading their
	// values. Restore this flag first so a saved current time is not discarded.
	var parametersData = data.getProperty("parameters", var());
	if (Array<var>* parameters = parametersData.getArray())
	{
		for (const var& parameter : *parameters)
		{
			if (parameter.getProperty("controlAddress", "").toString() == "/saveCurrentTime"
				&& (bool)parameter.getProperty("value", false))
			{
				currentTime->isSavable = true;
				break;
			}
		}
	}
	BaseItem::loadJSONDataInternal(data);
	layerManager->loadJSONData(data.getProperty(layerManager->shortName, var()));
	cueManager->loadJSONData(data.getProperty(cueManager->shortName, var()));
	isBeingEdited = data.getProperty("editing", false);

	if (Engine::mainEngine->isLoadingFile)
	{
		Engine::mainEngine->addEngineListener(this);
	}

}

void Sequence::onContainerParameterChangedInternal(Parameter* p)
{
	if (p == enabled)
	{

	}
	else if (p == currentTime)
	{
		const double updatePrevious = deliveredTimeChange ? deliveredTimeChange->previousTime : prevTime;
		const double updateCurrent = deliveredTimeChange ? deliveredTimeChange->currentTime : currentTime->doubleValue();
		if (isPlaying->boolValue() && !isSeeking && (!deliveredTimeChange || deliveredTimeChange->kind == TimeChangeKind::Playback))
		{
			float minTime = (float)jmin(updatePrevious, updateCurrent);
			float maxTime = (float)jmax(updatePrevious, updateCurrent);
			bool playingForward = updateCurrent >= updatePrevious;
			Array<TimeCue*> cues = cueManager->getCuesInTimespan(minTime, maxTime, !playingForward, playingForward);
			WeakReference<ControllableContainer> safeThis(this);
			const auto revision = transportRevision.load();
			if (cues.size() > 0) handleCueAction(cues[0]);
			if (safeThis == nullptr || transportRevision.load() != revision) return;
		}

		if ((!isPlaying->boolValue() || isSeeking) && timeIsDrivenByAudio()) hiResAudioTime = currentTime->floatValue();
		else if (getCurrentThreadId() != getThreadId()
			&& (!deliveredTimeChange || deliveredTimeChange->kind != TimeChangeKind::Playback))
		{
			GenericScopedLock lock(sequenceTimeLock);
			// Parameter feedback can arrive on the message thread after a playback
			// tick. Only a value different from the thread's target is an external seek.
			if (std::abs(currentTime->doubleValue() - targetTime) > 1.0e-9)
			{
				targetTime = currentTime->doubleValue();
				millisAtSetTime = Time::getMillisecondCounterHiRes();
				++playbackClockRevision;
			}
			//timeAtSetTime = timeIsDrivenByAudio() ? hiResAudioTime : currentTime->floatValue();
		}

		EvaluateMode e = evaluateOnSeek->getValueDataAsEnum<EvaluateMode>();
		bool shouldEvaluate = e == ALWAYS || (e == ONLY_PLAYING && isPlaying->boolValue()) || (e == ONLY_NOT_PLAYING && !isPlaying->boolValue());
		const TimeChange change = deliveredTimeChange ? *deliveredTimeChange
			: TimeChange { prevTime, currentTime->doubleValue(), TimeChangeKind::Seek, isPlaying->boolValue(), shouldEvaluate, transportRevision.load() };
		// Commit before consequences, which may seek recursively.
		prevTime = change.currentTime;
		WeakReference<ControllableContainer> safeThis(this);
		if (change.kind == TimeChangeKind::Loop)
		{
			sequenceListeners.call([safeThis, change](SequenceListener& listener)
			{
				auto* sequence = dynamic_cast<Sequence*>(safeThis.get());
				if (sequence && !sequence->isClearing && sequence->transportRevision.load() == change.revision)
					listener.sequenceLooped(sequence);
			});
			if (safeThis == nullptr || isClearing || transportRevision.load() != change.revision) return;
		}
		sequenceListeners.call([safeThis, change](SequenceListener& listener)
		{
			auto* sequence = dynamic_cast<Sequence*>(safeThis.get());
			if (sequence && !sequence->isClearing && sequence->transportRevision.load() == change.revision)
				listener.sequenceTimeChanged(sequence, change);
		});
	}
	else if (p == totalTime)
	{
		//float minViewTime = minSequenceTime;// jmax(minSequenceTime, totalTime->floatValue() / 100.f); //small hack to avoid UI hang when zooming too much

		currentTime->setRange(0, totalTime->floatValue());
		viewStartTime->setRange(0, totalTime->floatValue() - minViewTime->floatValue());
		viewEndTime->setRange(viewStartTime->floatValue() + minViewTime->floatValue(), totalTime->floatValue());
		sequenceListeners.call(&SequenceListener::sequenceTotalTimeChanged, this);
	}
	else if (p == isPlaying)
	{
		{
			const ScopedLock lock(sequenceTimeLock);
			audioClockArmed.store(false, std::memory_order_relaxed);
		}
		signalThreadShouldExit();
		notify();

		const bool playing = isPlaying->boolValue();
		// Joining the clock thread here made every later sequence keep playing
		// for the duration of the wait, so each pause pushed the tracks further apart.
		if (playing && getCurrentThreadId() != getThreadId())
			waitForThreadToExit(300);

		if (playing)
		{
			if (playSpeed->doubleValue() > 0.0
				&& currentTime->doubleValue() >= totalTime->doubleValue())
			{
				hiResAudioTime = 0;
				setCurrentTime(0, true, true); //if reached the end when hit play, go to 0
			}
			else if (playSpeed->doubleValue() < 0.0 && currentTime->doubleValue() <= 0.0)
			{
				hiResAudioTime = totalTime->doubleValue();
				setCurrentTime(hiResAudioTime, true, true);
			}

			prevTime = currentTime->floatValue();
		}

		sequenceListeners.call(&SequenceListener::sequencePlayStateChanged, this);
		sequenceNotifier.addMessage(new SequenceEvent(SequenceEvent::PLAY_STATE_CHANGED, this));

		if (playing)
		{
			audioClockArmed.store(true, std::memory_order_relaxed);
			if (!isThreadRunning()) startThread();
		}
	}
	else if (p == playSpeed)
	{
		if ((prevSpeed < 0 && playSpeed->floatValue() > 0) || (prevSpeed > 0 && playSpeed->floatValue() < 0))
		{
			sequenceListeners.call(&SequenceListener::sequencePlayDirectionChanged, this);
		}

		prevSpeed = playSpeed->floatValue();
		sequenceListeners.call(&SequenceListener::sequencePlaySpeedChanged, this);
	}
	else if (p == viewStartTime)
	{
		//float minViewTime = jmax(minSequenceTime, totalTime->floatValue() / 100.f); //small hack to avoid UI hang when zooming too much
		viewEndTime->setRange(viewStartTime->floatValue() + minViewTime->floatValue(), totalTime->floatValue()); //Should be a range value
	}
	else if (p == includeCurrentTimeInSave)
	{
		currentTime->isSavable = includeCurrentTimeInSave->boolValue();
	}

	if (p == fps || p == playSpeed)
	{
		float steps = fps->floatValue() / (playSpeed->floatValue() != 0 ? std::abs(playSpeed->floatValue()) : 1.0f);
		currentTime->unitSteps = steps;
		totalTime->unitSteps = steps;

		//right now this makes crash because of cross listener call during threads
		totalTime->setValue(totalTime->floatValue()); //force update
		setCurrentTime(currentTime->floatValue()); //force update
	}
}

void Sequence::onContainerTriggerTriggered(Trigger* t)
{
	if (t == playTrigger)
	{
		isPlaying->setValue(true);
	}
	else if (t == stopTrigger)
	{
		isPlaying->setValue(false);
		setCurrentTime(0, true, true);
	}
	else if (t == pauseTrigger)
	{
		isPlaying->setValue(false);
	}
	else if (t == finishTrigger)
	{
		isPlaying->setValue(false);
		sequenceListeners.call(&SequenceListener::sequenceFinished, this);
	}
	else if (t == togglePlayTrigger)
	{
		if (isPlaying->boolValue()) pauseTrigger->trigger();
		else playTrigger->trigger();

	}
	else if (t == prevCue)
	{
		setCurrentTime(cueManager->getPrevCueForTime(currentTime->floatValue(), 1), true, true, TimeChangeKind::Cue);
	}
	else if (t == nextCue)
	{
		setCurrentTime(cueManager->getNextCueForTime(currentTime->floatValue()), true, true, TimeChangeKind::Cue);
	}
}

void Sequence::onControllableStateChanged(Controllable* c)
{
	BaseItem::onControllableStateChanged(c);
	if (c == bpmPreview)
	{
		beatsPerBar->setEnabled(bpmPreview->enabled);
	}
}

void Sequence::parameterControlModeChanged(Parameter* p)
{
	BaseItem::parameterControlModeChanged(p);
	if (p == currentTime)
	{
		includeCurrentTimeInSave->setValue(currentTime->controlMode != Parameter::MANUAL);
		includeCurrentTimeInSave->setEnabled(currentTime->controlMode == Parameter::MANUAL);
	}
}

bool Sequence::handleRemoteControlData(Controllable* c, const juce::OSCMessage& m, const juce::String& cliendId)
{
	if (c == currentTime)
	{
		if (m.size() >= 1) setCurrentTime(OSCHelpers::getFloatArg(m[0]), true, true);
		return true;
	}
	return false;
}

String Sequence::getPanelName() const
{
	return niceName;
}

void Sequence::run()
{
	const double startMillis = Time::getMillisecondCounterHiRes();
	std::uint64_t observedClockRevision;
	{
		GenericScopedLock lock(sequenceTimeLock);
		millisAtSetTime = startMillis;
		targetTime = currentTime->doubleValue();
		observedClockRevision = playbackClockRevision;
	}

	followViewRange = viewEndTime->floatValue() - viewStartTime->floatValue();

	SequencePlaybackClock clock;
	clock.reset(startMillis, currentTime->doubleValue(), fps->intValue(), playSpeed->doubleValue());
	std::int64_t lastFrame = 0;

	while (!threadShouldExit())
	{
		const double millis = Time::getMillisecondCounterHiRes();
		double externalAnchorMillis;
		std::uint64_t clockRevision;
		{
			GenericScopedLock lock(sequenceTimeLock);
			externalAnchorMillis = millisAtSetTime;
			clockRevision = playbackClockRevision;
		}
		const int currentFPS = fps->intValue();
		const double currentSpeed = playSpeed->doubleValue();
		if (clockRevision != observedClockRevision
			|| currentFPS != clock.getFramesPerSecond()
			|| currentSpeed != clock.getSpeed())
		{
			const bool externallyReanchored = clockRevision != observedClockRevision;
			observedClockRevision = clockRevision;
			const double anchorMillis = externallyReanchored ? externalAnchorMillis : millis;
			clock.reset(anchorMillis, currentTime->doubleValue(), currentFPS, currentSpeed);
			lastFrame = 0;
		}

		const std::int64_t frame = clock.frameAt(millis);
		if (frame > lastFrame)
		{
			lastFrame = frame;
			const double frameTime = clock.timeForFrame(frame);
			const double frameDeadlineMillis = clock.deadlineForFrame(frame);
			{
				GenericScopedLock lock(sequenceTimeLock);
				targetTime = frameTime;
			}

			// A looping sequence must not briefly deactivate blocks at the clamped end point.
			if (!threadShouldExit() && isPlaying->boolValue()
				&& !isSeeking && (!loopParam->boolValue()
				|| (frameTime > 0 && frameTime < totalTime->doubleValue())))
				setCurrentTime(frameTime);

			double callbackTime;
			{
				GenericScopedLock lock(sequenceTimeLock);
				callbackTime = targetTime;
			}
			const bool cueSeeked = callbackTime != frameTime;
			const double evaluatedTime = cueSeeked ? callbackTime : frameTime;
			if (cueSeeked)
			{
				// A cue may seek from inside the current-time callback.
				clock.reset(frameDeadlineMillis, evaluatedTime, currentFPS, currentSpeed);
				lastFrame = 0;
			}

			if (currentSpeed > 0)
			{
				if (evaluatedTime >= totalTime->doubleValue())
				{
					if (loopParam->boolValue())
					{
						const double offset = std::fmod(evaluatedTime, totalTime->doubleValue());
						setCurrentTime(offset, true, true, TimeChangeKind::Loop);
						clock.reset(frameDeadlineMillis, offset, currentFPS, currentSpeed);
						lastFrame = 0;
					}
					else finishTrigger->trigger();
				}
			}
			else if (currentSpeed < 0)
			{
				if (evaluatedTime <= 0)
				{
					if (loopParam->boolValue())
					{
						double offset = std::fmod(evaluatedTime, totalTime->doubleValue());
						if (offset <= 0) offset += totalTime->doubleValue();
						setCurrentTime(offset, true, true, TimeChangeKind::Loop);
						clock.reset(frameDeadlineMillis, offset, currentFPS, currentSpeed);
						lastFrame = 0;
					}
					else finishTrigger->trigger();
				}
			}
		}

		const double millisToWait = clock.deadlineForFrame(lastFrame + 1)
			- Time::getMillisecondCounterHiRes();
		if (millisToWait > 0)
			wait(jmax(1, static_cast<int>(std::floor(millisToWait))));
	}
}

void Sequence::fileLoaded()
{
	Engine::mainEngine->removeEngineListener(this);
	if (isBeingEdited) selectThis();

	handleStartAtLoad();
}

void Sequence::handleStartAtLoad()
{
	if (startAtLoad->boolValue())
	{
		playTrigger->trigger();
	}
}


void Sequence::audioDeviceIOCallbackWithContext(const float* const* inputChannelData,
	int numInputChannels,
	float* const* outputChannelData,
	int numOutputChannels,
	int numSamples,
	const AudioIODeviceCallbackContext& context)
{
	for (int i = 0; i < numOutputChannels; ++i) FloatVectorOperations::clear(outputChannelData[i], numSamples);

	if (isPlaying->boolValue() && audioClockArmed.load(std::memory_order_relaxed) && sampleRate > 0)
	{
		hiResAudioTime += (numSamples / sampleRate) * playSpeed->floatValue();
	}
}
void Sequence::audioDeviceAboutToStart(AudioIODevice*)
{
	updateSampleRate();
}

void Sequence::audioDeviceStopped()
{
}
