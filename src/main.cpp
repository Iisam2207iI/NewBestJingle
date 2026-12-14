#include <Geode/Geode.hpp>

using namespace geode::prelude;

static float lastPercent  = 0;
static float levelPercent = 0;

static bool isEnabled = false;

// "Play on Death": the new best is only announced when you die, not the moment you pass it
static bool onDeathOnly = false;
static bool passedBest  = false;

static void playJingle() {
	auto system = FMODAudioEngine::get()->m_system;
	FMOD::Channel* channel;
	FMOD::Sound* sound;

	auto soundPath = Mod::get()->getSettingValue<asp::fs::Path>("customSound");

	if (soundPath == "No custom sound")
		soundPath = Mod::get()->getResourcesDir() / "weird-route-jingle.mp3";

	system->createSound(soundPath.c_str(), FMOD_DEFAULT, nullptr, &sound);
	system->playSound(sound, nullptr, false, &channel);
	channel->setVolume((float)Mod::get()->getSettingValue<int>("volume") / 100.0f);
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

	auto imagePath = Mod::get()->getSettingValue<asp::fs::Path>("customImage");

	if (imagePath == "No custom image")
		return;

	auto sprite = CCSprite::create(imagePath.c_str());

	if (!sprite)
		return; // file missing or not a readable image

	auto winSize = CCDirector::get()->getWinSize();

	// size is a percentage of the screen height
	float size = (float)Mod::get()->getSettingValue<int>("imageSize") / 100.0f;
	float height = sprite->getContentSize().height;

	if (height > 0.f)
		sprite->setScale(winSize.height * size / height);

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

		levelPercent = m_level->getNormalPercent();
		lastPercent = 0;
	}
};
