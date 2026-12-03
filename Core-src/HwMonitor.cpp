/*
 * HwMonitor - см. HwMonitor.h. Не компилировалось и не проверялось на Haiku.
 */
#include "HwMonitor.h"

#include <MediaRoster.h>
#include <MediaNode.h>
#include <ParameterWeb.h>
#include <String.h>

#include <stdio.h>
#include <string.h>
#include <vector>

namespace {

struct Saved {
	int32	node;		// media_node::node
	int32	param;		// ID параметра
	int32	value;		// прежнее значение
	bool	loopback;	// true - «Loopback mute», false - «Выключить звук» у входа карты
};

std::vector<Saved>	sSaved;
bool				sOn = false;

bool IsLoopbackName(const char *name)
{
	if (name == NULL)
		return false;
	BString n(name);
	n.ToLower();
	return n.FindFirst("loopback") >= 0;
}

// Узлы, в параметрах которых ищем петлю: аудиовыход и аудиовход системы (у multi_audio это один узел).
int CollectNodes(BMediaRoster *roster, media_node *nodes)
{
	int count = 0;
	media_node n;
	if (roster->GetAudioOutput(&n) == B_OK)
		nodes[count++] = n;
	if (roster->GetAudioInput(&n) == B_OK) {
		bool dup = false;
		for (int i = 0; i < count; i++)
			if (nodes[i].node == n.node) { dup = true; break; }
		if (dup)
			roster->ReleaseNode(n);
		else
			nodes[count++] = n;
	}
	return count;
}

BDiscreteParameter *AsLoopback(BParameter *p)
{
	if (p == NULL || p->Type() != BParameter::B_DISCRETE_PARAMETER)
		return NULL;
	if (!IsLoopbackName(p->Name()))
		return NULL;
	return dynamic_cast<BDiscreteParameter*>(p);
}

// Заглушка («Выключить звук») входа карты с заданным именем группы: дискретный параметр в группе с этим именем.
BDiscreteParameter *AsInputMute(BParameter *p, const char *inputName)
{
	if (inputName == NULL || inputName[0] == 0 || p == NULL || p->Type() != BParameter::B_DISCRETE_PARAMETER)
		return NULL;
	if (p->Kind() != NULL && strcmp(p->Kind(), B_INPUT_MUX) == 0)
		return NULL;
	if (p->Group() == NULL || p->Group()->Name() == NULL || strcmp(p->Group()->Name(), inputName) != 0)
		return NULL;
	return dynamic_cast<BDiscreteParameter*>(p);
}

// Группа параметра (имя выхода) равна name.
bool GroupIs(BParameter *p, const char *name)
{
	return p->Group() != NULL && p->Group()->Name() != NULL && strcmp(p->Group()->Name(), name) == 0;
}

}	// namespace

bool HwMonitor::Available()
{
	BMediaRoster *roster = BMediaRoster::Roster();
	if (roster == NULL)
		return false;
	media_node nodes[2];
	const int count = CollectNodes(roster, nodes);
	bool found = false;
	for (int i = 0; i < count && !found; i++) {
		BParameterWeb *web = NULL;
		if (roster->GetParameterWebFor(nodes[i], &web) == B_OK && web != NULL) {
			for (int32 k = 0; k < web->CountParameters(); k++)
				if (AsLoopback(web->ParameterAt(k)) != NULL) { found = true; break; }
			delete web;
		}
	}
	for (int i = 0; i < count; i++)
		roster->ReleaseNode(nodes[i]);
	return found;
}

status_t HwMonitor::Set(bool on, const char *inputName, const char *outputName)
{
	BMediaRoster *roster = BMediaRoster::Roster();
	if (roster == NULL)
		return B_ERROR;
	media_node nodes[2];
	const int count = CollectNodes(roster, nodes);
	status_t result = B_NAME_NOT_FOUND;
	const bool firstOn = on && !sOn;			// запоминаем прежнее состояние только при первом включении
	if (firstOn)
		sSaved.clear();

	for (int i = 0; i < count; i++) {
		BParameterWeb *web = NULL;
		if (roster->GetParameterWebFor(nodes[i], &web) != B_OK || web == NULL)
			continue;
		for (int32 k = 0; k < web->CountParameters(); k++) {
			BParameter *p = web->ParameterAt(k);
			BDiscreteParameter *d = AsLoopback(p);
			bool loop = (d != NULL);
			if (d == NULL)
				d = AsInputMute(p, inputName);
			if (d == NULL)
				continue;
			int32 value = 0;
			bool known = false;			// это значение уже запомнено при прежнем включении
			for (size_t q = 0; q < sSaved.size(); q++)
				if (sSaved[q].node == nodes[i].node && sSaved[q].param == d->ID()) { known = true; break; }
			if (on && !known) {
				size_t size = sizeof(value);
				bigtime_t when = 0;
				if (d->GetValue(&value, &size, &when) == B_OK) {
					Saved s = { nodes[i].node, d->ID(), value, loop };
					sSaved.push_back(s);
				}
			}
			int32 want = 0;				// on: 0 = не заглушено
			if (on && loop && outputName != NULL && outputName[0] != 0 && !GroupIs(d, outputName))
				want = 1;				// выбран другой выход: этот глушим
			if (!on) {
				bool have = false;
				for (size_t s = 0; s < sSaved.size(); s++)
					if (sSaved[s].node == nodes[i].node && sSaved[s].param == d->ID()) {
						want = sSaved[s].value;
						have = true;
						break;
					}
				if (!have) {
					if (!loop)
						continue;		// вход, которого не трогали, не меняем
					want = 1;			// петлю без запомненного значения глушим
				}
			}
			status_t err = d->SetValue(&want, sizeof(want), 0);
			fprintf(stderr, "BeAE: %s '%s' (parameter %d) -> %d: %s\n", loop ? "loopback" : "input mute",
				d->Name(), (int)d->ID(), (int)want, strerror(err));
			if (err == B_OK && loop)
				result = B_OK;
		}
		delete web;
	}
	for (int i = 0; i < count; i++)
		roster->ReleaseNode(nodes[i]);

	if (result == B_OK) {
		sOn = on;
		if (!on)
			sSaved.clear();
	}
	return result;
}

void HwMonitor::Outputs(std::vector<BString> &names)
{
	names.clear();
	BMediaRoster *roster = BMediaRoster::Roster();
	if (roster == NULL)
		return;
	media_node nodes[2];
	const int count = CollectNodes(roster, nodes);
	for (int i = 0; i < count; i++) {
		BParameterWeb *web = NULL;
		if (roster->GetParameterWebFor(nodes[i], &web) == B_OK && web != NULL) {
			for (int32 k = 0; k < web->CountParameters(); k++) {
				BDiscreteParameter *d = AsLoopback(web->ParameterAt(k));
				if (d == NULL)
					continue;
				BString n(d->Group() != NULL && d->Group()->Name() != NULL ? d->Group()->Name() : d->Name());
				bool dup = false;
				for (size_t j = 0; j < names.size(); j++)
					if (names[j] == n) { dup = true; break; }
				if (!dup)
					names.push_back(n);
			}
			delete web;
		}
	}
	for (int i = 0; i < count; i++)
		roster->ReleaseNode(nodes[i]);
}

bool HwMonitor::IsOn()
{
	return sOn;
}

void HwMonitor::Restore()
{
	if (sOn)
		Set(false);
}
