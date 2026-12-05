/*
  ==============================================================================

    SequenceTransportUI.h
    Created: 20 Nov 2016 2:24:35pm
    Author:  Ben Kuper

  ==============================================================================
*/

#pragma once

class SequenceTransportUI :
	public Component,
	public Sequence::AsyncListener,
	public Parameter::AsyncListener
{
public:
	SequenceTransportUI(Sequence * _sequence);
	virtual ~SequenceTransportUI();

	Sequence * sequence;
	WeakReference<Inspectable> sequenceRef;

	TimeLabel timeLabel;
	TimeLabel timeStepLabel;
	TimeLabel totalTimeLabel;

	std::unique_ptr<TriggerImageUI> togglePlayUI;
	std::unique_ptr<TriggerImageUI> stopUI;
	std::unique_ptr<TriggerImageUI> prevCueUI;
	std::unique_ptr<TriggerImageUI> nextCueUI;
	std::unique_ptr<BoolToggleUI> loopUI;
	std::unique_ptr<BoolToggleUI> followUI;
	std::unique_ptr<BoolToggleUI> snapUI;

	// Transport toggle that mirrors viewFollowTime Never ↔ Playing Only.
	std::unique_ptr<BoolParameter> followEnabled;

	void resized() override;

	void newMessage(const Sequence::SequenceEvent & e) override;
	void newMessage(const Parameter::ParameterEvent& e) override;

	static Image createFollowIcon();
	void syncFollowToggleFromSequence();
	void applyFollowToggleToSequence();

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SequenceTransportUI)
};
