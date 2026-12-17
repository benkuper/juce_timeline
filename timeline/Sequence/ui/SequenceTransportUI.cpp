/*
  ==============================================================================

    SequenceTransportUI.cpp
    Created: 20 Nov 2016 2:24:35pm
    Author:  Ben Kuper

  ==============================================================================
*/


SequenceTransportUI::SequenceTransportUI(Sequence* _sequence) :
	sequence(_sequence),
	sequenceRef(_sequence),
	timeLabel(_sequence->currentTime),
	timeStepLabel(_sequence->currentTime),
    totalTimeLabel(_sequence->totalTime)
{
	timeLabel.maxFontHeight = 16;
	timeLabel.showLabel = false;
	timeLabel.useCustomTextColor = true;
	timeLabel.customTextColor = Colour(0xff4ade80);
	timeLabel.updateUIParams();

	totalTimeLabel.maxFontHeight = 12;
	totalTimeLabel.useCustomTextColor = true;
	totalTimeLabel.customTextColor = TEXT_COLOR.darker();
	totalTimeLabel.showLabel = false;
	totalTimeLabel.updateUIParams();

	timeStepLabel.maxFontHeight = 12;
	timeStepLabel.useCustomTextColor = true;
	timeStepLabel.customTextColor = TEXT_COLOR.darker(.2f);
	timeStepLabel.showLabel = false;
	timeStepLabel.setShowStepsMode(true);
	timeStepLabel.updateUIParams();

	addAndMakeVisible(&timeLabel);
	addAndMakeVisible(&totalTimeLabel);
	addAndMakeVisible(&timeStepLabel);
	 
	togglePlayUI.reset(sequence->togglePlayTrigger->createImageUI(ImageCache::getFromMemory(TimelineBinaryData::play_png, TimelineBinaryData::play_pngSize)));
	stopUI.reset(sequence->stopTrigger->createImageUI(ImageCache::getFromMemory(TimelineBinaryData::stop_png, TimelineBinaryData::stop_pngSize)));
	nextCueUI.reset(sequence->nextCue->createImageUI(ImageCache::getFromMemory(TimelineBinaryData::nextcue_png, TimelineBinaryData::nextcue_pngSize)));
	prevCueUI.reset(sequence->prevCue->createImageUI(ImageCache::getFromMemory(TimelineBinaryData::prevcue_png, TimelineBinaryData::prevcue_pngSize)));
	loopUI.reset(sequence->loopParam->createToggle(ImageCache::getFromMemory(TimelineBinaryData::loop_png, TimelineBinaryData::loop_pngSize)));
	snapUI.reset(sequence->autoSnap->createToggle(ImageCache::getFromMemory(TimelineBinaryData::snap_png, TimelineBinaryData::snap_pngSize)));

	const bool following = sequence->viewFollowTime->getValueDataAsEnum<Sequence::ViewFollowMode>()
		!= Sequence::ViewFollowMode::Never;
	followEnabled.reset(new BoolParameter("Follow", "Keep the playhead visible in the timeline view", following));
	followEnabled->isSavable = false;
	followEnabled->hideInEditor = true;
	followUI.reset(followEnabled->createToggle(createFollowIcon()));

	addAndMakeVisible(togglePlayUI.get());
	addAndMakeVisible(stopUI.get());
	addAndMakeVisible(nextCueUI.get());
	addAndMakeVisible(prevCueUI.get());
	addAndMakeVisible(loopUI.get());
	addAndMakeVisible(followUI.get());
	addAndMakeVisible(snapUI.get());

	followEnabled->addAsyncParameterListener(this);
	sequence->viewFollowTime->addAsyncParameterListener(this);
	sequence->addAsyncCoalescedSequenceListener(this);
}

SequenceTransportUI::~SequenceTransportUI()
{
	if (followEnabled != nullptr)
		followEnabled->removeAsyncParameterListener(this);

	if (!sequenceRef.wasObjectDeleted())
	{
		sequence->viewFollowTime->removeAsyncParameterListener(this);
		sequence->removeAsyncSequenceListener(this);
	}

	togglePlayUI = nullptr;
	stopUI = nullptr;
	nextCueUI = nullptr;
	prevCueUI = nullptr;
	loopUI = nullptr;
	followUI = nullptr;
	snapUI = nullptr;
	followEnabled = nullptr;
}

Image SequenceTransportUI::createFollowIcon()
{
	Image img(Image::ARGB, 32, 32, true);
	Graphics g(img);
	g.fillAll(Colours::transparentBlack);

	const Colour c(0xffb0f0b0);
	g.setColour(c);

	// View frame
	g.drawRoundedRectangle(5.5f, 8.5f, 21.0f, 15.0f, 2.0f, 1.6f);

	// Playhead
	g.drawLine(16.0f, 5.0f, 16.0f, 27.0f, 2.0f);

	// Small caret under the playhead (suggests tracking)
	Path caret;
	caret.addTriangle(16.0f, 27.5f, 12.5f, 31.0f, 19.5f, 31.0f);
	g.fillPath(caret);

	return img;
}

void SequenceTransportUI::syncFollowToggleFromSequence()
{
	if (sequenceRef.wasObjectDeleted() || followEnabled == nullptr) return;
	const bool following = sequence->viewFollowTime->getValueDataAsEnum<Sequence::ViewFollowMode>()
		!= Sequence::ViewFollowMode::Never;
	if (followEnabled->boolValue() != following)
		followEnabled->setValue(following);
}

void SequenceTransportUI::applyFollowToggleToSequence()
{
	if (sequenceRef.wasObjectDeleted() || followEnabled == nullptr) return;
	const auto mode = followEnabled->boolValue()
		? Sequence::ViewFollowMode::PlayingOnly
		: Sequence::ViewFollowMode::Never;
	if (sequence->viewFollowTime->getValueDataAsEnum<Sequence::ViewFollowMode>() != mode)
		sequence->viewFollowTime->setValueWithData(static_cast<int>(mode));
}

void SequenceTransportUI::resized()
{
	Rectangle<int> r = getLocalBounds().reduced(2);
	Rectangle<int> pr = r.removeFromBottom(24);
	r.removeFromBottom(2);

	Rectangle<int> tr = r;
	Rectangle<int> tickCol = tr.removeFromRight(40);
	tr.removeFromLeft(40);
	const int timeRow = jmax(14, tr.getHeight() / 2);
	timeLabel.setBounds(tr.removeFromTop(timeRow));
	timeStepLabel.setBounds(tickCol.removeFromTop(timeRow));
	totalTimeLabel.setBounds(tr);

	togglePlayUI->setBounds(pr.removeFromLeft(pr.getHeight()).reduced(2,0));
	stopUI->setBounds(pr.removeFromLeft(pr.getHeight()).reduced(4, 2));
	prevCueUI->setBounds(pr.removeFromLeft(pr.getHeight()).reduced(2));
	nextCueUI->setBounds(pr.removeFromLeft(pr.getHeight()).reduced(2));
	loopUI->setBounds(pr.removeFromLeft(30).reduced(2));
	followUI->setBounds(pr.removeFromLeft(30).reduced(4));
	snapUI->setBounds(pr.removeFromLeft(30).reduced(4));
}

void SequenceTransportUI::newMessage(const Sequence::SequenceEvent& e)
{
	if (e.type == e.PLAY_STATE_CHANGED)
	{
		if (!sequenceRef.wasObjectDeleted())
		{
			togglePlayUI->forceDrawTriggering = sequence->isPlaying->boolValue();
			togglePlayUI->repaint();
		}
	}
}

void SequenceTransportUI::newMessage(const Parameter::ParameterEvent& e)
{
	if (e.type != Parameter::ParameterEvent::VALUE_CHANGED) return;

	if (e.parameter == followEnabled.get())
	{
		applyFollowToggleToSequence();
		return;
	}

	if (!sequenceRef.wasObjectDeleted() && e.parameter == sequence->viewFollowTime)
		syncFollowToggleFromSequence();
}
