#include <iostream>
#include <fstream>
#include <vector>
#include <cmath>
#include <cstdlib>
#include <set>
#include <limits>
#include <algorithm>
#include "Random.hpp"
//--------------------------------------------------------------------
using namespace std;
//--------------------------------------------------------------------
/// A relation description
struct Relation {
   /// The cardinality
   unsigned cardinality;
   /// The attribute sizes
   vector<unsigned> attributes;
};
//--------------------------------------------------------------------
/// A join edge
struct Join {
   /// The end points
   unsigned left,right;
   /// The selectivity
   double selectivity;
   // FK metadata — populated only for fk-* queries
   bool     fkfk                 = false;  // true → FK/FK, false → PK/FK
   unsigned fkTable              = ~0u;    // index of FK table (PK/FK only)
   unsigned pkTable              = ~0u;    // index of PK table (PK/FK only)
   unsigned joinDomain           = 0;      // key domain used for this join
   unsigned discarded            = 0;      // Zipf-drawn rows dropped from domain (PK/FK only)
   unsigned fkAttr               = 0;      // attr index in FK table (PK/FK) or 'at' table (FK/FK)
   unsigned pkAttr               = 0;      // attr index in PK table (PK/FK) or 'other' table (FK/FK)
   unsigned atNode               = ~0u;    // which node was 'at' during computation (for FK/FK left/right mapping)
   double   preScaledSelectivity = 0.0;   // selectivity before uniform scaling
};
//--------------------------------------------------------------------
static Relation buildRelation(RandomSource& random)
   // Build a relation
{
   Relation result;
   // Relation sizes
   unsigned sizeP=RandomUniform(random,1,100).next();
   if (sizeP<=15) { // class S
      result.cardinality=RandomUniform(random,10,100).next();
   } else if (sizeP<=45) { // class M
      result.cardinality=RandomUniform(random,100,1000).next();
   } else if (sizeP<=80) { // class L
      result.cardinality=RandomUniform(random,1000,10000).next();
   } else { // class XL
      result.cardinality=RandomUniform(random,10000,100000).next();
   }

   // Adding attributes
   unsigned domain=1;
   while (true) {
      unsigned attrP=RandomUniform(random,1,100).next();
      unsigned d;
      if (attrP<=5) { // class S
         d=RandomUniform(random,2,10).next();
      } else if (attrP<=55) { // class M
         d=RandomUniform(random,10,100).next();
      } else if (attrP<=85) { // class L
         d=RandomUniform(random,100,500).next();
      } else { // class XL
         d=RandomUniform(random,500,1000).next();
      }
      // Check
      if (d*domain>result.cardinality) {
         if (result.attributes.empty())
            result.attributes.push_back(result.cardinality);
         break;
      }
      result.attributes.push_back(d);
      domain*=d;
   }

   return result;
}
//--------------------------------------------------------------------
static void createJoinEdge(RandomSource& random,const vector<Relation>& relations,vector<Join>& joins,unsigned a,unsigned b,bool foreignKey,double sf=1.0)
   // Write a join edge
{
   double sel;
   if (foreignKey) {
      // will be computed later
      sel=0;
   } else {
      unsigned da=relations[a].attributes[RandomUniform(random,0,relations[a].attributes.size()-1).next()];
      unsigned db=relations[b].attributes[RandomUniform(random,0,relations[b].attributes.size()-1).next()];
      sel=sf/static_cast<double>(max(da,db));
   }
   Join j;
   j.left=a;
   j.right=b;
   j.selectivity=sel;
   joins.push_back(j);
}
//--------------------------------------------------------------------
static void createChain(RandomSource& random,const vector<Relation>& relations,vector<Join>& joins,bool foreignKey)
   // Create a chain query
{
   for (unsigned index=1;index<relations.size();index++)
      createJoinEdge(random,relations,joins,index-1,index,foreignKey);
}
//--------------------------------------------------------------------
static void createCycle(RandomSource& random,const vector<Relation>& relations,vector<Join>& joins,bool foreignKey)
   // Create a cycle query
{
   for (unsigned index=1;index<relations.size();index++)
      createJoinEdge(random,relations,joins,index-1,index,foreignKey);
   createJoinEdge(random,relations,joins,relations.size()-1,0,foreignKey);
}
//--------------------------------------------------------------------
static void createStar(RandomSource& random,const vector<Relation>& relations,vector<Join>& joins,bool foreignKey)
   // Create a star query
{
   unsigned maxRel=0;
   for (unsigned index=1;index<relations.size();index++)
      if (relations[index].cardinality>relations[maxRel].cardinality)
         maxRel=index;
   for (unsigned index=0;index<relations.size();index++)
      if (index!=maxRel)
         createJoinEdge(random,relations,joins,maxRel,index,foreignKey);
}
//--------------------------------------------------------------------
static void createClique(RandomSource& random,const vector<Relation>& relations,vector<Join>& joins,bool foreignKey,double sf)
   // Create a clique query
{
   for (unsigned index=0;index<relations.size();index++)
      for (unsigned index2=index+1;index2<relations.size();index2++)
         createJoinEdge(random,relations,joins,index,index2,foreignKey,sf);
}
//--------------------------------------------------------------------
static void createGrid(RandomSource& random,const vector<Relation>& relations,vector<Join>& joins,bool foreignKey)
   // Create a grid query
{
   for (unsigned index=1;index<relations.size();index++)
      createJoinEdge(random,relations,joins,index-1,index,foreignKey);
   createJoinEdge(random,relations,joins,relations.size()-1,0,foreignKey);

   unsigned upperHalf=relations.size()/2;
   for (unsigned index=0;index+1<upperHalf;index++)
      createJoinEdge(random,relations,joins,index,(2*upperHalf)-1-index,foreignKey);
}
//--------------------------------------------------------------------
static void createTree(RandomSource& random,const vector<Relation>& relations,vector<Join>& joins,bool foreignKey)
   // Create a join query
{
   RandomUniform nodeIter(random,0,relations.size()-1);
   set<unsigned> visited;
   unsigned current=0;
   visited.insert(current);
   while (visited.size()<relations.size()) {
      unsigned next=nodeIter.next();
      if (!visited.count(next)) {
         createJoinEdge(random,relations,joins,current,next,foreignKey);
         visited.insert(next);
      }
      current=next;
   }
}
//--------------------------------------------------------------------
namespace {
//--------------------------------------------------------------------
struct RelationInfo { unsigned edges,cardinality,id; bool operator<(const RelationInfo& r) const { return (edges>r.edges)||((edges==r.edges)&&(cardinality>r.cardinality)); } };
//--------------------------------------------------------------------
static void computeForeignKeySelectivitiesRec(RandomSource& random,unsigned at,const vector<Relation>& relations,vector<bool>& visited,vector<Join>& joins)
   // Recursively compute all selectivites
{
   bool first=!visited[at];
   visited[at]=true;

   // Search for neighbors
   vector<unsigned> toVisit;
   for (vector<Join>::iterator iter=joins.begin(),limit=joins.end();iter!=limit;++iter) {
      // Already set?
      if ((*iter).selectivity>0) continue;

      // Check for neighbor
      unsigned other;
      if (at==((*iter).left)) other=(*iter).right; else
      if (at==((*iter).right)) other=(*iter).left; else
         continue;

      // Pick attribute domains and compute base selectivites
      unsigned ia=RandomUniform(random,0,relations[at].attributes.size()-1).next();
      unsigned da=relations[at].attributes[ia];
      unsigned ib=RandomUniform(random,0,relations[other].attributes.size()-1).next();
      unsigned db=relations[other].attributes[ib];

      // Do we have a foreign key join?
      if ((!visited[other])&&(RandomUniform(random,0,100).next()<=90)) {
         bool chooseB=true; //(RandomUniform(random,0,1).next());
         unsigned domain=chooseB?db:da;
         unsigned discarded=RandomZipf(random,0,domain-1,2.0).next();
         double sel=static_cast<double>(domain-discarded)/static_cast<double>(domain);

         // Does this create a cycle? Then take the base selectivity. Otherwise adjust
         if (visited[other]) {
            (*iter).selectivity=sel;
         } else {
            (*iter).selectivity=sel/static_cast<double>(relations[other].cardinality);
            visited[other]=true;
         }
         (*iter).fkfk       = false;
         (*iter).fkTable    = at;
         (*iter).pkTable    = other;
         (*iter).joinDomain = domain;
         (*iter).discarded  = discarded;
         (*iter).fkAttr     = ia;
         (*iter).pkAttr     = ib;
         (*iter).atNode     = at;
      } else {
         unsigned ia=RandomUniform(random,0,relations[at].attributes.size()-1).next();
         unsigned da=relations[at].attributes[ia];
         unsigned ib=RandomUniform(random,0,relations[other].attributes.size()-1).next();
         unsigned db=relations[other].attributes[ib];
         (*iter).selectivity=0.001/static_cast<double>(max(da,db));
         if (first)
            (*iter).selectivity=(*iter).selectivity/static_cast<double>(min((relations[at].cardinality+99)/100,relations[other].cardinality));
         visited[other]=true;
         (*iter).fkfk       = true;
         (*iter).joinDomain = static_cast<unsigned>(max(da,db));
         (*iter).fkAttr     = ia;
         (*iter).pkAttr     = ib;
         (*iter).atNode     = at;
      }
      toVisit.push_back(other);
   }

   // Visit all neighbors
   for (vector<unsigned>::const_iterator iter=toVisit.begin(),limit=toVisit.end();iter!=limit;++iter)
      if (RandomUniform(random,0,100).next()<=10)
         computeForeignKeySelectivitiesRec(random,*iter,relations,visited,joins);
}
//--------------------------------------------------------------------
}
//--------------------------------------------------------------------
static unsigned computeForeignKeySelectivities(RandomSource& random,const vector<Relation>& relations,vector<Join>& joins)
   // Compute selectivites for foreign-key joins; returns index of the tree root relation
{
   // Sort relations, we want to handle big relations with high out-degree first
   vector<RelationInfo> relationOrder;
   vector<bool> visited;
   relationOrder.resize(relations.size());
   visited.resize(relations.size());
   for (unsigned index=0;index<relationOrder.size();index++) {
      relationOrder[index].edges=0;
      relationOrder[index].cardinality=relations[index].cardinality;
      relationOrder[index].id=index;
      visited[index]=false;
   }
   for (vector<Join>::const_iterator iter=joins.begin(),limit=joins.end();iter!=limit;++iter) {
      relationOrder[(*iter).left].edges++;
      relationOrder[(*iter).right].edges++;
   }
   sort(relationOrder.begin(),relationOrder.end());

   // Start with the first relation, the rest must be connected
   visited[relationOrder[0].id]=true;
   for (unsigned index=0;index<relationOrder.size();index++)
      computeForeignKeySelectivitiesRec(random,relationOrder[index].id,relations,visited,joins);

   return relationOrder[0].id;
}
//--------------------------------------------------------------------
int main(int argc,char* argv[])
{
   // Check command line arguments
   if (argc<5) {
      cout << "usage: " << argv[0] << " [graphtype] [relations] [seedstart] [seedstop]" << endl;
      return 1;
   }
   unsigned type;
   bool foreignKey=false;
   if (string(argv[1])=="chain") type=0; else
   if (string(argv[1])=="cycle") type=1; else
   if (string(argv[1])=="star") type=2; else
   if (string(argv[1])=="clique") type=3; else
   if (string(argv[1])=="grid") type=4; else
   if (string(argv[1])=="tree") type=5; else
   if (string(argv[1])=="fk-chain") { foreignKey=true; type=0; } else
   if (string(argv[1])=="fk-cycle") { foreignKey=true; type=1; } else
   if (string(argv[1])=="fk-star") { foreignKey=true; type=2; } else
   if (string(argv[1])=="fk-clique") { foreignKey=true; type=3; } else
   if (string(argv[1])=="fk-grid") { foreignKey=true; type=4; } else
   if (string(argv[1])=="fk-tree") { foreignKey=true; type=5; } else {
      cout << "unknown graph type " << argv[1] << endl;
      return 1;
   }
   bool useJSON=(argc>5)&&(string(argv[5])=="--json");
   string dotFile;
   for (int i=6;i<argc;i++)
      if (string(argv[i])=="--dot" && i+1<argc) { dotFile=argv[i+1]; break; }

   // Loop over all seed
   cout.precision(numeric_limits<double>::digits10+1);
   unsigned seedStart=atoi(argv[3]),seedStop(atoi(argv[4]));
   for (unsigned seed=seedStart;seed<=seedStop;seed++) {
      // Build relations
      RandomSource random(seed);
      vector<Relation> relations;
      relations.resize(atoi(argv[2]));
      for (unsigned index=0;index<relations.size();index++) {
         relations[index]=buildRelation(random);
         if (foreignKey)
            relations[index].cardinality*=1000;
      }

      // Output graph description for the relations
      if (useJSON) {
         cout << "{" << endl << " \"relations\": [" << endl;
         for (unsigned index=0;index<relations.size();index++) {
            cout << "  {\"name\": \"r" << index << "\", \"baseTable\": \"\", \"cardinality\": " << relations[index].cardinality << ", \"unfilteredCardinality\": " << relations[index].cardinality;
            if (foreignKey) {
               cout << ", \"attribute_domains\": [";
               for (unsigned a=0;a<relations[index].attributes.size();a++) {
                  if (a>0) cout << ", ";
                  cout << relations[index].attributes[a];
               }
               cout << "]";
            }
            cout << "}" << ((index+1<relations.size())?",":"") << endl;
         }
         cout << " ]," << endl;
      } else {
         cout << "graph " << argv[1] << relations.size() << "_" << seed << endl;
         for (unsigned index=0;index<relations.size();index++)
            cout << "relation r" << (index+1) << " " << relations[index].cardinality << endl;
      }

      // Output edges
      vector<Join> joins;
      switch (type) {
         case 0: createChain(random,relations,joins,foreignKey); break;
         case 1: createCycle(random,relations,joins,foreignKey); break;
         case 2: createStar(random,relations,joins,foreignKey); break;
         case 3: { double sf=foreignKey?1:(2*relations.size()); createClique(random,relations,joins,foreignKey,sf); } break;
         case 4: createGrid(random,relations,joins,foreignKey); break;
         case 5: createTree(random,relations,joins,foreignKey); break;
      }

      // Fix up join selectivity
      unsigned treeRoot=0;
      if (foreignKey)
         treeRoot=computeForeignKeySelectivities(random,relations,joins);

      // Snapshot selectivities before scaling
      for (unsigned index=0;index<joins.size();index++)
         joins[index].preScaledSelectivity=joins[index].selectivity;

      // Scale the joins
      long double resultCard=1;
      for (unsigned index=0;index<relations.size();index++)
         resultCard=resultCard*static_cast<long double>(relations[index].cardinality);
      for (unsigned index=0;index<joins.size();index++)
         resultCard*=static_cast<long double>(joins[index].selectivity);
      static const double minSize = 10000000, maxSize = 1000000000;
      long double scaleFactor=1.0;
      if (resultCard<minSize) {
         scaleFactor=pow(minSize/resultCard,1.0/static_cast<long double>(joins.size()));
         if ((!foreignKey)&&((joins.size()>=200)&&(scaleFactor<0.1))) scaleFactor=0.1;
         for (unsigned index=0;index<joins.size();index++)
            joins[index].selectivity*=scaleFactor;
      } else if ((resultCard>maxSize)&&(!foreignKey)) {
         scaleFactor=pow(maxSize/resultCard,1.0/static_cast<long double>(joins.size()));
         if ((joins.size()>=200)&&(scaleFactor<0.1)) scaleFactor=0.1;
         for (unsigned index=0;index<joins.size();index++)
            joins[index].selectivity*=scaleFactor;
      }

      // Write the edge
      if (useJSON) {
         cout << " \"joins\": [" << endl;
         for (unsigned index=0;index<joins.size();index++) {
            cout << "  {\"relations\": [\"r" << joins[index].left << "\", \"r" << joins[index].right << "\"]";
            if (foreignKey) {
               if (joins[index].fkfk) {
                  unsigned leftAttr  = (joins[index].atNode==joins[index].left)  ? joins[index].fkAttr : joins[index].pkAttr;
                  unsigned rightAttr = (joins[index].atNode==joins[index].left)  ? joins[index].pkAttr : joins[index].fkAttr;
                  unsigned leftDomain  = relations[joins[index].left].attributes[leftAttr];
                  unsigned rightDomain = relations[joins[index].right].attributes[rightAttr];
                  cout << ", \"type\": \"fkfk\""
                       << ", \"join_domain\": " << joins[index].joinDomain
                       << ", \"r" << joins[index].left  << "_attr_domain\": " << leftDomain
                       << ", \"r" << joins[index].left  << "_attr_idx\": "    << leftAttr
                       << ", \"r" << joins[index].right << "_attr_domain\": " << rightDomain
                       << ", \"r" << joins[index].right << "_attr_idx\": "    << rightAttr;
               } else {
                  unsigned fkDomain = relations[joins[index].fkTable].attributes[joins[index].fkAttr];
                  unsigned pkDomain = relations[joins[index].pkTable].attributes[joins[index].pkAttr];
                  cout << ", \"type\": \"pkfk\""
                       << ", \"fk_table\": \"r" << joins[index].fkTable << "\""
                       << ", \"pk_table\": \"r" << joins[index].pkTable << "\""
                       << ", \"join_domain\": " << joins[index].joinDomain
                       << ", \"discarded\": " << joins[index].discarded
                       << ", \"r" << joins[index].fkTable << "_attr_domain\": " << fkDomain
                       << ", \"r" << joins[index].fkTable << "_attr_idx\": "   << joins[index].fkAttr
                       << ", \"r" << joins[index].pkTable << "_attr_domain\": " << pkDomain
                       << ", \"r" << joins[index].pkTable << "_attr_idx\": "   << joins[index].pkAttr;
               }
            }
            cout << "}" << ((index+1<joins.size())?",":"") << endl;
         }
         cout << " ]," << endl << " \"sizes\": [" << endl;
         for (unsigned index=0;index<joins.size();index++) {
            cout << "  {\"relations\": [\"r" << joins[index].left << "\", \"r" << joins[index].right << "\"], \"cardinality\": " << (long long)floor(joins[index].selectivity*relations[joins[index].left].cardinality*relations[joins[index].right].cardinality);
            if (foreignKey) {
               cout << ", \"unscaled_cardinality\": " << (long long)floor(joins[index].preScaledSelectivity*relations[joins[index].left].cardinality*relations[joins[index].right].cardinality);
            }
            cout << "}" << ((index+1<joins.size())?",":"") << endl;
         }
         cout << " ]";
         if (foreignKey) {
            cout << "," << endl
                 << " \"tree_root\": \"r" << treeRoot << "\"," << endl
                 << " \"scale_factor\": " << static_cast<double>(scaleFactor);
         }
         cout << endl << "}";
      } else {
         for (unsigned index=0;index<joins.size();index++)
            cout << "join r" << (joins[index].left+1) << " - r" << (joins[index].right+1) << " " << joins[index].selectivity << endl;
      }

      // Write DOT tree file if requested (fk-* only, last seed wins for multi-seed runs)
      if (!dotFile.empty()&&foreignKey) {
         ofstream dot(dotFile);
         dot << "digraph {" << endl;
         dot << "  rankdir=TB;" << endl;
         // Nodes annotated with cardinality
         for (unsigned index=0;index<relations.size();index++)
            dot << "  r" << index << " [label=\"r" << index << "\\n" << relations[index].cardinality << "\"];" << endl;
         // Edges: PK/FK as solid arrows (fk→pk), FK/FK as dashed double-headed
         for (unsigned index=0;index<joins.size();index++) {
            if (joins[index].fkfk) {
               dot << "  r" << joins[index].left << " -> r" << joins[index].right
                   << " [style=dashed, label=\"fkfk\\ndom=" << joins[index].joinDomain << "\", dir=none];" << endl;
            } else {
               dot << "  r" << joins[index].fkTable << " -> r" << joins[index].pkTable
                   << " [label=\"pkfk\\ndom=" << joins[index].joinDomain
                   << "\\ndisc=" << joins[index].discarded << "\"];" << endl;
            }
         }
         dot << "}" << endl;
      }

      // Final newline as separator
      cout << endl;
   }
}
//--------------------------------------------------------------------
