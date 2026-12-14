#include <Geode/Geode.hpp>
#include <map>
#include <random>
#include <string>
#include <vector>

using namespace geode::prelude;

static float lastPercent  = 0;
static float levelPercent = 0;

static bool isEnabled = false;

// "Play on Death": the new best is only announced when you die, not the moment you pass it
static bool onDeathOnly = false;
static bool passedBest  = false;

static constexpr int SLOTS = 5; // sounds and images you can add (each with its own chance)

// ---------------------------------------------------------------------------
// settings helpers
// ---------------------------------------------------------------------------

// slot 1 keeps the old setting names, so your saved choice stays
static std::string slotKey(char const* base, int slot) {
	return slot == 1 ? std::string(base) : fmt::format("{}{}", base, slot);
}

static std::mt19937& rng() {
	static std::mt19937 gen{std::random_device{}()};
	return gen;
}

// picks an index at random, a bigger weight is more likely; -1 if there is nothing to pick
static int pickWeighted(std::vector<int> const& weights) {
	int total = 0;
	for (int w : weights)
		total += w;

	if (total <= 0)
		return -1;

	int r = std::uniform_int_distribution<int>(0, total - 1)(rng());

	for (size_t i = 0; i < weights.size(); i++) {
		if (r < weights[i])
			return static_cast<int>(i);
		r -= weights[i];
	}

	return -1;
}

// ---------------------------------------------------------------------------
// sounds
// ---------------------------------------------------------------------------

static std::string defaultJinglePath() {
	asp::fs::Path path = Mod::get()->getResourcesDir() / "weird-route-jingle.mp3";
	return std::string(path.c_str());
}

// Sounds are loaded once and kept, so playing one on a death does not have to
// decode the file first (that was a source of delay).
static std::map<std::string, FMOD::Sound*> soundCache;

static FMOD::Sound* loadSound(std::string const& path) {
	auto it = soundCache.find(path);
	if (it != soundCache.end())
		return it->second;

	FMOD::Sound* sound = nullptr;
	auto system = FMODAudioEngine::get()->m_system;

	if (system->createSound(path.c_str(), FMOD_DEFAULT, nullptr, &sound) != FMOD_OK || !sound)
		return nullptr;

	soundCache[path] = sound;
	return sound;
}

struct SoundChoice {
	std::string path;
	int weight;
};

// the sounds that can be picked: slot 1 (the default jingle if no custom sound is set)
// and every other slot that has a file
static std::vector<SoundChoice> soundChoices() {
	std::vector<SoundChoice> choices;

	for (int slot = 1; slot <= SLOTS; slot++) {
		int weight = (int)Mod::get()->getSettingValue<int64_t>(slotKey("soundChance", slot));

		if (weight <= 0)
			continue;

		auto path = Mod::get()->getSettingValue<asp::fs::Path>(slotKey("customSound", slot));

		if (path == "No custom sound") {
			if (slot == 1)
				choices.push_back({ defaultJinglePath(), weight });
			continue;
		}

		choices.push_back({ std::string(path.c_str()), weight });
	}

	return choices;
}

static void preloadSounds() {
	for (auto const& choice : soundChoices())
		loadSound(choice.path);
}

static void playSoundFile(std::string const& path) {
	auto sound = loadSound(path);

	// the chosen file could not be loaded: fall back to the default jingle
	if (!sound)
		sound = loadSound(defaultJinglePath());

	if (!sound)
		return;

	auto system = FMODAudioEngine::get()->m_system;
	FMOD::Channel* channel = nullptr;

	// start paused so volume and trim are applied before anything is heard
	if (system->playSound(sound, nullptr, true, &channel) != FMOD_OK || !channel)
		return;

	channel->setVolume((float)Mod::get()->getSettingValue<int64_t>("volume") / 100.0f);

	// trim: skip the first milliseconds of the file
	unsigned int trim = (unsigned int)std::max<int64_t>(0, Mod::get()->getSettingValue<int64_t>("trimStart"));
	unsigned int length = 0;
	sound->getLength(&length, FMOD_TIMEUNIT_MS);

	if (trim > 0 && trim < length)
		channel->setPosition(trim, FMOD_TIMEUNIT_MS);

	channel->setPaused(false);
}

static void playJingle() {
	auto choices = soundChoices();

	std::vector<int> weights;
	for (auto const& choice : choices)
		weights.push_back(choice.weight);

	int index = pickWeighted(weights);

	playSoundFile(index >= 0 ? choices[index].path : defaultJinglePath());
}

// ---------------------------------------------------------------------------
// Custom image: shown together with the sound, stays fully visible for a while,
// then fades out. Both times are settings.
// ---------------------------------------------------------------------------
class NewBestImage : public CCNode {
protected:
	CCSprite* m_sprite = nullptr;
	float m_hold = 0.f;
	float m_fade = 0.f;
	float m_time = 0.f;

public:
	static NewBestImage* create(CCSprite* sprite, float hold, float fade) {
		auto ret = new NewBestImage();
		if (ret && ret->init()) {
			ret->m_sprite = sprite;
			ret->m_hold = hold;
			ret->m_fade = fade;
			ret->addChild(sprite);
			ret->scheduleUpdate();
			ret->autorelease();
			return ret;
		}
		CC_SAFE_DELETE(ret);
		return nullptr;
	}

	void update(float dt) override {
		m_time += dt;

		if (m_time >= m_hold + m_fade) {
			// done: remove the image and free its texture so it does not stay in memory
			auto texture = m_sprite->getTexture();
			this->removeFromParentAndCleanup(true);
			if (texture)
				CCTextureCache::get()->removeTexture(texture);
			return;
		}

		if (m_time > m_hold && m_fade > 0.f) {
			float t = (m_time - m_hold) / m_fade;
			m_sprite->setOpacity(static_cast<GLubyte>(255.f * (1.f - t)));
		}
	}
};

static void showImage(PlayLayer* pl) {
	if (!pl || !pl->m_uiLayer)
		return;

	// every slot that has an image can be picked, by its chance
	std::vector<std::string> paths;
	std::vector<int> weights;

	for (int slot = 1; slot <= SLOTS; slot++) {
		int weight = (int)Mod::get()->getSettingValue<int64_t>(slotKey("imageChance", slot));

		if (weight <= 0)
			continue;

		auto path = Mod::get()->getSettingValue<asp::fs::Path>(slotKey("customImage", slot));

		if (path == "No custom image")
			continue;

		paths.push_back(std::string(path.c_str()));
		weights.push_back(weight);
	}

	int index = pickWeighted(weights);

	if (index < 0)
		return;

	auto sprite = CCSprite::create(paths[index].c_str());

	if (!sprite)
		return; // file missing or not a readable image

	auto winSize = CCDirector::get()->getWinSize();
	auto imageSize = sprite->getContentSize();

	if (imageSize.width > 0.f && imageSize.height > 0.f) {
		if (Mod::get()->getSettingValue<bool>("imageStretch")) {
			// fill the whole screen, the image gets squashed / stretched to fit
			sprite->setScaleX(winSize.width / imageSize.width);
			sprite->setScaleY(winSize.height / imageSize.height);
		}
		else {
			// size is a percentage of the screen height
			float size = (float)Mod::get()->getSettingValue<int64_t>("imageSize") / 100.0f;
			sprite->setScale(winSize.height * size / imageSize.height);
		}
	}

	sprite->setPosition(ccp(winSize.width / 2.f, winSize.height / 2.f));

	float hold = (float)Mod::get()->getSettingValue<double>("imageHoldTime");
	float fade = (float)Mod::get()->getSettingValue<double>("imageFadeTime");

	// replace an image that is still showing
	if (auto old = pl->m_uiLayer->getChildByID("new-best-image"_spr))
		old->removeFromParent();

	auto image = NewBestImage::create(sprite, hold, fade);

	if (!image)
		return;

	image->setID("new-best-image"_spr);
	pl->m_uiLayer->addChild(image, 1000);
}

static void announceNewBest(PlayLayer* pl) {
	playJingle();
	showImage(pl);
}

#include <Geode/modify/PlayLayer.hpp>
class $modify(MyPlayLayer, PlayLayer) {
	void postUpdate(float dt) {
		PlayLayer::postUpdate(dt);

		if (!isEnabled)
			return;

		if (levelPercent == 0.0f || levelPercent == 100.0f || m_isPlatformer)
			return;

		float currentPercent = getCurrentPercent();

		if (!m_isTestMode && !m_isPracticeMode && lastPercent < levelPercent && currentPercent >= levelPercent) {
			if (onDeathOnly)
				passedBest = true; // wait for the death
			else
				announceNewBest(this);
		}

		lastPercent = currentPercent;
	}

	void destroyPlayer(PlayerObject* player, GameObject* object) {
		PlayLayer::destroyPlayer(player, object);

		if (!isEnabled || !passedBest)
			return;

		// only a real death counts (noclip and similar keep the player alive)
		if (!player || !player->m_isDead)
			return;

		passedBest = false;
		announceNewBest(this);
	}

	void resetLevel() {
		PlayLayer::resetLevel();

		passedBest = false;
		isEnabled = Mod::get()->getSettingValue<bool>("enabled");

		if (!isEnabled)
			return;

		onDeathOnly = Mod::get()->getSettingValue<bool>("playOnDeath");

		// load the sounds now, so nothing has to be decoded at the moment of the death
		preloadSounds();

		levelPercent = m_level->getNormalPercent();
		lastPercent = 0;
	}
};
