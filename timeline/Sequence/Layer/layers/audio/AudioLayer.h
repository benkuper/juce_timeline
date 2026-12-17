/*
  ==============================================================================

	AudioLayer.h
	Created: 20 Nov 2016 3:08:41pm
	Author:  Ben Kuper

  ==============================================================================
*/

#pragma once

#include <atomic>
#include <vector>

class AudioLayerProcessor;

class AudioLayer :
	public SequenceLayer,
	public AudioLayerClip::ClipListener,
	public AudioLayerClipManager::ManagerListener,
	public Thread,
	public Inspectable::InspectableListener,
	public EngineListener
{
public:
	AudioLayer(Sequence* sequence, var params);
	~AudioLayer();

	AudioLayerClipManager clipManager;

	AudioProcessorGraph* currentGraph;

	WeakReference<AudioLayerClip> currentClip;
	AudioLayerProcessor* currentProcessor;

	ControllableContainer channelsCC;
	Array<int> selectedOutChannels;
	Array<int> clipLocalChannels;
	var channelsData; //for ghosting
	// Chosen outputs, kept apart from the channel toggles. Rebuilding those
	// toggles makes the current choice their default, so a normal save drops it.
	Array<int> routedOutputChannels;
	bool hasRoutedOutputChannels;

	FloatParameter* volume;
	FloatParameter* panning;
	FloatParameter* enveloppe;
	BoolParameter* routeMonoToAllChannels;

	int numActiveInputs;
	int numActiveOutputs;

	AudioProcessorGraph::NodeID graphID;
	static int graphIDIncrement;
	AudioProcessorGraph::NodeID audioOutputGraphID;

	//Volume animation
	float targetVolume;
	Automation* volumeInterpolationAutomation;
	WeakReference<Inspectable> volumeAutomationRef;
	float volumeInterpolationTime;
	bool stopAtVolumeInterpolationFinish;

	std::atomic<unsigned int> audioDiscontinuityCounter { 0 };
	void requestAudioDeclick() { audioDiscontinuityCounter.fetch_add(1, std::memory_order_relaxed); }
	std::atomic<bool> sequenceLoopPending { false };

	FloatParameter* metronomeVolume;
	FileParameter* bip1File;
	FileParameter* bip2File;

	ControllableContainer metronomeCC;
	Array<int> metronomeOutChannels;
	Array<int> metronomeLocalChannels;
	Array<int> routedMetronomeChannels;
	bool hasRoutedMetronomeChannels;
	std::unique_ptr<Metronome> metronome;
	SpinLock metronomeLock;
	int prevMetronomeBeat;
	var metronomeData; //for ghosting

	//safety
	bool settingAudioGraph;

	virtual void clearItem() override;

	void setAudioProcessorGraph(AudioProcessorGraph* graph, AudioProcessorGraph::NodeID graphOutputID = AudioProcessorGraph::NodeID(2));
	void refreshOutputChannels();
	void rememberRouting(ControllableContainer& container, Array<int>& indices, bool& hasRouting);
	void applyRememberedRouting();
	void adoptSavedRoutingFromParameters();
	virtual AudioLayerProcessor* createAudioLayerProcessor();

	virtual int getNodeGraphIDIncrement() { return graphIDIncrement++; }

	virtual AudioLayerClip* createAudioClip();

	virtual void updateCurrentClip();

	void itemAdded(LayerBlock* clip) override;
	void itemsAdded(Array<LayerBlock*> clips) override;
	void itemRemoved(LayerBlock* clip) override;
	void itemsRemoved(Array<LayerBlock*> clips) override;

	void clipSourceLoaded(AudioLayerClip* clip) override;

	virtual void updateSelectedOutChannels();
	virtual void updateSelectedOutChannelsInternal() {}
	void updatePlayConfigDetails();

	void updateClipConfig(AudioLayerClip* clip, bool updateOutputChannelRemapping = true);

	virtual float getVolumeFactor();
	virtual void setVolume(float value, float time = 0, Automation* automation = nullptr, bool stopSequenceAtFinish = false);

	void resetMetronome();

	void onContainerParameterChangedInternal(Parameter* p) override;
	void onControllableFeedbackUpdateInternal(ControllableContainer* cc, Controllable* c) override;
	void onControllableStateChanged(Controllable* c) override;

	void selectAll(bool addToSelection = false) override;

	virtual var getJSONData(bool includeNonOverriden = false) override;
	virtual void loadJSONDataInternal(var data) override;

	virtual void afterLoadJSONDataInternal() override;
	virtual void fileLoaded() override;

	virtual SequenceLayerPanel* getPanel() override;
	virtual SequenceLayerTimeline* getTimelineUI() override;

	void sequenceCurrentTimeChanged(Sequence*, float prevTime, bool evaluatedSkippedData) override;
	void sequenceLooped(Sequence*) override;
	void sequencePlayStateChanged(Sequence*) override;
	void sequencePlaySpeedChanged(Sequence*) override;
	void sequencePlayDirectionChanged(Sequence*) override;

	static AudioLayer* create(Sequence* sequence, var params) { return new AudioLayer(sequence, params); }
	virtual String getTypeString() const override { return "Audio"; }

	virtual void getSnapTimes(Array<float>* arrayToFill) override;

	//For volume interpolation
	void run() override;

	void inspectableDestroyed(Inspectable* i) override;

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AudioLayer)

};


class AudioLayerProcessor :
	public AudioProcessor
{
public:
	AudioLayerProcessor(AudioLayer* layer);
	~AudioLayerProcessor();

	AudioLayer* layer;

	const int minEnveloppeSamples = 1024;
	int rmsCount;
	float tempRMS;
	float currentEnveloppe;

	AudioBuffer<float> clipBuffer;
	std::vector<float> lastOutputSamples;
	std::vector<float> transitionStartSamples;
	unsigned int lastAudioDiscontinuity = 0;
	int declickSamples = 1;
	int declickSamplesRemaining = 0;
	void applyDeclick(AudioBuffer<float>& buffer);
	void applyClipEdgeFade(AudioBuffer<float>& buffer, AudioLayerClip& clip, double sourcePosition, int startSample, int numSamples);

	void clear();

	// Hérité via AudioProcessor
	virtual const String getName() const override;
	virtual void prepareToPlay(double sampleRate, int maximumExpectedSamplesPerBlock) override;
	virtual void releaseResources() override;
	virtual void processBlock(AudioBuffer<float>& buffer, MidiBuffer& midiMessages) override;
	virtual double getTailLengthSeconds() const override;
	virtual bool acceptsMidi() const override;
	virtual bool producesMidi() const override;
	virtual AudioProcessorEditor* createEditor() override;
	virtual bool hasEditor() const override;
	virtual int getNumPrograms() override;
	virtual int getCurrentProgram() override;
	virtual void setCurrentProgram(int index) override;
	virtual const String getProgramName(int index) override;
	virtual void changeProgramName(int index, const String& newName) override;
	virtual void getStateInformation(juce::MemoryBlock& destData) override;
	virtual void setStateInformation(const void* data, int sizeInBytes) override;
};
