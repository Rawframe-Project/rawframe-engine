// The contact report: each body's Contact3D filled from a step's event
// streams and what touches it now (moved out of physics.cpp).
#include "contacts.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <tuple>
#include <utility>

namespace rawframe::physics3d {

namespace {

world::EntityHandle ownerOf(const ContactReport& report, m3ShapeId shape) {
    return shapeOwner(*report.owners, shape);
}

Contact3D* contactOf(world::World& world, const ContactReport& report, world::EntityHandle entity) {
    return entity.isNull() ? nullptr : static_cast<Contact3D*>(world.writeErased(entity, report.contact));
}

bool dynamic(const m3World* world, m3ShapeId shape) {
    return m3Body_GetType(world, m3Shape_GetBody(world, shape)) == m3_dynamicBody;
}

/// Whether two bodies touch, of a contact listed. One with no impulse is an
/// edge that a body passes, or a level seam that it rolls over: nothing there
/// holds it. Of two that nothing moves there never is one.
bool touches(const m3World* world, const m3ContactData& contact) {
    const std::span kImpulses =
        std::span{contact.normalImpulses}.first(static_cast<std::size_t>(std::max(contact.pointCount, 0)));
    return !kImpulses.empty() && (std::ranges::any_of(kImpulses,
                                                      [](float impulse) {
                                                          return impulse > 0;
                                                      }) ||
                                  (!dynamic(world, contact.shapeIdA) && !dynamic(world, contact.shapeIdB)));
}

} // namespace

void reportContacts(world::World& world, const ContactReport& report) {
    for (const Row& row : *report.rows) {
        if (Contact3D* const kContact = contactOf(world, report, row.entity)) {
            *kContact = Contact3D{};
        }
    }
    const m3ContactEvents kContacts = m3World_GetContactEvents(report.physics);
    for (std::int32_t index = 0; index < kContacts.beginCount; ++index) {
        ++report.statistics->contactsBegun;
        for (const m3ShapeId kShape : {kContacts.beginEvents[index].shapeIdA, kContacts.beginEvents[index].shapeIdB}) {
            if (Contact3D* const kContact = contactOf(world, report, ownerOf(report, kShape))) {
                ++kContact->began;
            }
        }
    }
    for (std::int32_t index = 0; index < kContacts.endCount; ++index) {
        for (const m3ShapeId kShape : {kContacts.endEvents[index].shapeIdA, kContacts.endEvents[index].shapeIdB}) {
            if (Contact3D* const kContact = contactOf(world, report, ownerOf(report, kShape))) {
                ++kContact->ended;
            }
        }
    }
    for (std::int32_t index = 0; index < kContacts.hitCount; ++index) {
        const m3ContactHitEvent& event = kContacts.hitEvents[index];
        const world::EntityHandle kA = ownerOf(report, event.shapeIdA);
        const world::EntityHandle kB = ownerOf(report, event.shapeIdB);
        for (const auto& [kSelf, kOther, kSign] : {std::tuple{kA, kB, 1.0F}, std::tuple{kB, kA, -1.0F}}) {
            Contact3D* const kContact = contactOf(world, report, kSelf);
            if (kContact == nullptr || (!kContact->hit.isNull() && event.approachSpeed <= kContact->hitSpeed)) {
                continue;
            }
            kContact->hit = kOther;
            kContact->hitSpeed = event.approachSpeed;
            kContact->hitNormalX = event.normal.x * kSign;
            kContact->hitNormalY = event.normal.y * kSign;
            kContact->hitNormalZ = event.normal.z * kSign;
        }
    }
    report.met->clear();
    const m3SensorEvents kOverlaps = m3World_GetSensorEvents(report.physics);
    const auto kPair = [&report](m3ShapeId one, m3ShapeId other) {
        const world::EntityHandle kOne = ownerOf(report, one);
        const world::EntityHandle kOther = ownerOf(report, other);
        return kOne < kOther ? std::pair{kOne, kOther} : std::pair{kOther, kOne};
    };
    for (std::int32_t index = 0; index < kOverlaps.beginCount; ++index) {
        const auto kBetween =
            kPair(kOverlaps.beginEvents[index].sensorShapeId, kOverlaps.beginEvents[index].visitorShapeId);
        if (kBetween.first.isNull() || kBetween.first == kBetween.second || ++(*report.overlapping)[kBetween] != 1) {
            continue;
        }
        ++report.statistics->overlapsBegun;
        physics::StepOverlaps::add(report.met->entered, kBetween.first, kBetween.second);
        for (const auto& [kSelf, kOther] :
             {std::pair{kBetween.first, kBetween.second}, std::pair{kBetween.second, kBetween.first}}) {
            if (Contact3D* const kContact = contactOf(world, report, kSelf)) {
                ++kContact->entered;
                kContact->visitor = kContact->visitor.isNull() ? kOther : kContact->visitor;
            }
        }
    }
    for (std::int32_t index = 0; index < kOverlaps.endCount; ++index) {
        const auto kFound =
            (*report.overlapping)
                .find(kPair(kOverlaps.endEvents[index].sensorShapeId, kOverlaps.endEvents[index].visitorShapeId));
        if (kFound == (*report.overlapping).end() || --kFound->second != 0) {
            continue;
        }
        for (const world::EntityHandle kSide : {kFound->first.first, kFound->first.second}) {
            if (Contact3D* const kContact = contactOf(world, report, kSide)) {
                ++kContact->exited;
            }
        }
        physics::StepOverlaps::add(report.met->exited, kFound->first.first, kFound->first.second);
        (*report.overlapping).erase(kFound);
    }
    for (const auto& [kOne, kOther] : *report.departed) {
        for (const world::EntityHandle kSide : {kOne, kOther}) {
            if (Contact3D* const kContact = contactOf(world, report, kSide)) {
                ++kContact->exited;
            }
        }
        // One that is gone from the World has no name any more.
        physics::StepOverlaps::add(report.met->exited,
                                   world.alive(kOne) ? kOne : world::EntityHandle{},
                                   world.alive(kOther) ? kOther : world::EntityHandle{});
    }
    report.departed->clear();
    report.met->sort();
    // What touches and overlaps now.
    for (const auto& [kBetween, kShapes] : (*report.overlapping)) {
        for (const world::EntityHandle kSide : {kBetween.first, kBetween.second}) {
            if (Contact3D* const kContact = contactOf(world, report, kSide)) {
                ++kContact->overlapping;
            }
        }
    }
    // One pass over the pairs of the World: a list for each body goes through
    // all of them each time.
    report.touching->resize(std::max<std::size_t>(report.touching->size(), 16));
    std::int32_t total = m3World_GetContactData(
        report.physics, report.touching->data(), static_cast<std::int32_t>(report.touching->size()));
    if (static_cast<std::size_t>(total) > report.touching->size()) {
        report.touching->resize(static_cast<std::size_t>(total));
        total = m3World_GetContactData(report.physics, report.touching->data(), total);
    }
    for (const m3ContactData& kEach : std::span{*report.touching}.first(static_cast<std::size_t>(total))) {
        if (!touches(report.physics, kEach)) {
            continue;
        }
        for (const m3ShapeId kShape : {kEach.shapeIdA, kEach.shapeIdB}) {
            if (Contact3D* const kContact = contactOf(world, report, ownerOf(report, kShape))) {
                ++kContact->touching;
            }
        }
    }
}

} // namespace rawframe::physics3d
