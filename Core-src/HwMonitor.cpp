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

status_t HwMonitor::Set(bool on)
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
			BDiscreteParameter *d = AsLoopback(web->ParameterAt(k));
			if (d == NULL)
				continue;
			int32 value = 0;
			if (firstOn) {
				size_t size = sizeof(value);
				bigtime_t when = 0;
				if (d->GetValue(&value, &size, &when) == B_OK) {
					Saved s = { nodes[i].node, d->ID(), value };
					sSaved.push_back(s);
				}
			}
			int32 want = 0;				// on: 0 = не заглушено
			if (!on) {
				want = 1;				// запасной вариант, если прежнее значение не найдено: заглушить
				for (size_t s = 0; s < sSaved.size(); s++)
					if (sSaved[s].node == nodes[i].node && sSaved[s].param == d->ID()) {
						want = sSaved[s].value;
						break;
					}
			}
			status_t err = d->SetValue(&want, sizeof(want), 0);
			fprintf(stderr, "BeAE: loopback '%s' (parameter %d) -> %d: %s\n", d->Name(), (int)d->ID(), (int)want, strerror(err));
			if (err == B_OK)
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

bool HwMonitor::IsOn()
{
	return sOn;
}

void HwMonitor::Restore()
{
	if (sOn)
		Set(false);
}
