#ifndef H_Random
#define H_Random
//---------------------------------------------------------------------------
#include <vector>
//---------------------------------------------------------------------------
/// A source for uniform integers
class RandomSource
{
   private:
   /// Size of the internal baffer
   static const unsigned bufferSize = 256;

   /// Internal state
   unsigned aa,bb,cc;
   /// Internal state
   unsigned internal[bufferSize];

   /// The buffer
   unsigned buffer[bufferSize];
   /// Position within the buffer
   unsigned pos;

   /// Initiailize
   void setup(const unsigned* seed);
   /// Calculcate new values
   void refill();

   public:
   /// Constructor
   RandomSource();
   /// Constructor
   explicit RandomSource(unsigned int seed);

   /// Return the next integer
   unsigned next() { if (pos>=bufferSize) refill(); return buffer[pos++]; }
};
//---------------------------------------------------------------------------
/// A uniformly distributed double in [0,1]
class RandomDouble
{
   private:
   /// The source of randomness
   RandomSource& source;

   public:
   /// Constructor
   RandomDouble(RandomSource& source);

   /// The next value
   double next();
};
//---------------------------------------------------------------------------
/// A uniform distribution
class RandomUniform
{
   private:
   /// The source of randomness
   RandomSource& source;
   /// Bounds
   unsigned lower,upper,bound,div;

   public:
   /// Constructor
   RandomUniform(RandomSource& source,unsigned lower,unsigned upper);

   /// Change the range
   void setRange(unsigned lower,unsigned upper);
   /// Get the range
   unsigned getLower() const { return lower; }
   /// Get the range
   unsigned getUpper() const { return upper; }

   /// The next value
   unsigned next();
};
//---------------------------------------------------------------------------
/// A zipf distribution
class RandomZipf
{
   private:
   /// The source of randomness
   RandomSource& source;
   /// Bounds
   unsigned lower,upper;
   /// The parameter
   double z;
   /// The precomputed domain
   std::vector<unsigned long long> domain;

   public:
   /// Constructor
   RandomZipf(RandomSource& source,unsigned lower,unsigned upper,double z);

   /// Change the range
   void setRange(unsigned lower,unsigned upper,double z);

   /// The next value
   unsigned next();
};
//---------------------------------------------------------------------------
/// Mixes a domain
class RandomDomain
{
   private:
   /// Bounds
   unsigned lower,upper;
   /// The mix
   std::vector<unsigned> domain;

   public:
   /// Constructor
   RandomDomain();
   /// Constructor
   RandomDomain(RandomSource& source,unsigned lower,unsigned upper);

   /// Change the range
   void setRange(RandomSource& source,unsigned lower,unsigned upper);

   /// Mix a value
   unsigned mix(unsigned value) const { return domain[value-lower]; }
};
//---------------------------------------------------------------------------
template <class T> void shuffle(RandomSource& random,std::vector<T>& data)
   // Shuffle a vector with entries
{
   for (unsigned index=0;index<data.size();index++) {
      // Check the size
      unsigned len=data.size()-index;
      if (len<=1) continue;

      // Choose a swap partner
      unsigned index2=index+RandomUniform(random,0,len-1).next();

      // And swap
      if (index!=index2)
         std::swap(data[index],data[index2]);
   }
}
//---------------------------------------------------------------------------
/// A global seed used when creating RandomSources without explicit seed
static unsigned globalSeed = 0;
//---------------------------------------------------------------------------
void RandomSource::setup(const unsigned* seed)
// Initialize
{
      aa=bb=cc=0;

      unsigned a,b,c,d,e,f,g,h;
      a=b=c=d=e=f=g=h=0x9e3779b9;
      #define mix(a,b,c,d,e,f,g,h) { a^=b<<11; d+=a; b+=c; b^=c>>2;  e+=b; c+=d; c^=d<<8;  f+=c; d+=e; d^=e>>16; g+=d; e+=f; e^=f<<10; h+=e; f+=g; f^=g>>4;  a+=f; g+=h; g^=h<<8;  b+=g; h+=a; h^=a>>9;  c+=h; a+=b; }
      for (int index=0;index<4;++index)
            mix(a,b,c,d,e,f,g,h);
      for (unsigned index=0;index<bufferSize;index+=8) {
            a+=seed[index];   b+=seed[index+1]; c+=seed[index+2]; d+=seed[index+3];
            e+=seed[index+4]; f+=seed[index+5]; g+=seed[index+6]; h+=seed[index+7];
            mix(a,b,c,d,e,f,g,h);
            internal[index]=a;   internal[index+1]=b; internal[index+2]=c; internal[index+3]=d;
            internal[index+4]=e; internal[index+5]=f; internal[index+6]=g; internal[index+7]=h;
      }
      for (unsigned index=0;index<bufferSize;index+=8) {
            a+=internal[index];   b+=internal[index+1]; c+=internal[index+2]; d+=internal[index+3];
            e+=internal[index+4]; f+=internal[index+5]; g+=internal[index+6]; h+=internal[index+7];
            mix(a,b,c,d,e,f,g,h);
            internal[index]=a;   internal[index+1]=b; internal[index+2]=c; internal[index+3]=d;
            internal[index+4]=e; internal[index+5]=f; internal[index+6]=g; internal[index+7]=h;
      }
      #undef mix

      // Buffer is initially empty
      pos=bufferSize;
}
//---------------------------------------------------------------------------
RandomSource::RandomSource()
// Constructor
{
      unsigned seeds[bufferSize];
      for (unsigned index=0;index<bufferSize;index++)
            seeds[index]=globalSeed^index;
      setup(seeds);
      // Increment seed to produce different values for the next source
      globalSeed++;
}
//---------------------------------------------------------------------------
RandomSource::RandomSource(unsigned seed)
// Constructor
{
      unsigned seeds[bufferSize];
      for (unsigned index=0;index<bufferSize;index++)
            seeds[index]=seed^index;
      setup(seeds);
}
//---------------------------------------------------------------------------
void RandomSource::refill()
// Calculate new values
{
      unsigned cc=this->cc+1;
      unsigned bb=this->bb+cc;
      unsigned aa=this->aa;
      for (unsigned index=0;index<bufferSize;++index) {
            unsigned x=internal[index];
            switch (index&3) {
                  case 0: aa^=(aa<<13); break;
                  case 1: aa^=(aa>>6);  break;
                  case 2: aa^=(aa<<2);  break;
                  case 3: aa^=(aa>>16); break;
            }
            aa+=internal[(index+128)%bufferSize];
            unsigned y;
            internal[index]=y=internal[(x>>2)%bufferSize]+aa+bb;
            buffer[index]=bb=internal[(y>>10)%bufferSize]+x;
      }
      this->aa=aa;
      this->bb=bb;
      this->cc=cc;
      pos=0;
}
//---------------------------------------------------------------------------
RandomDouble::RandomDouble(RandomSource& source)
: source(source)
// Constructor
{
}
//---------------------------------------------------------------------------
double RandomDouble::next()
// Get the next value
{
      // Construct an 64bit value first
      unsigned long long value=(static_cast<unsigned long long>(source.next())<<32)|static_cast<unsigned long long>(source.next());

      // Derive a double value from it
      static const unsigned shift = 64-52;
      static const double div=static_cast<double>(static_cast<unsigned long long>(1)<<52);

      unsigned long long raw=(value<<shift)>>shift;
      double val=static_cast<double>(raw)/div;

      return val;
}
//---------------------------------------------------------------------------
RandomUniform::RandomUniform(RandomSource& source,unsigned lower,unsigned upper)
: source(source)
// Constructor
{
      setRange(lower,upper);
}
//---------------------------------------------------------------------------
void RandomUniform::setRange(unsigned lower,unsigned upper)
// Change the range
{
      this->lower=lower;
      this->upper=upper;

      const unsigned maxUnsigned = ~static_cast<unsigned>(0);
      unsigned delta=upper-lower+1;

      bound=maxUnsigned-(maxUnsigned%delta);
      div=bound/delta;
}
//---------------------------------------------------------------------------
unsigned RandomUniform::next()
// The next value
{
      while (true) {
            unsigned x=source.next();
            if (x>=bound) continue;
            return lower+(x/div);
      }
}
//---------------------------------------------------------------------------
RandomZipf::RandomZipf(RandomSource& source,unsigned lower,unsigned upper,double z)
: source(source)
// Constructor
{
      setRange(lower,upper,z);
}
//---------------------------------------------------------------------------
static unsigned long long approx(double val)
// Approximate a double with an integer. This avoids rounding problems on some platforms
{
      unsigned long long left=0,right=~left;
      while (left<right) {
            unsigned long long middle=left+((right-left)/2);
            if (middle>val) {
                  right=middle;
            } else if (middle<val) {
                  left=middle+1;
            } else {
                  return middle;
            }
      }
      return left;
}
//---------------------------------------------------------------------------
void RandomZipf::setRange(unsigned lower,unsigned upper,double z)
// Change the range
{
      // Set the bounds
      this->lower=lower;
      this->upper=upper;
      this->z=z;

      // Prepare the domain
      unsigned width=upper-lower+1;
      domain.resize(width);

      // Compute the parameter
      double harmonic=0.0,j=0.0;
      for (unsigned index=0;index<width;index++) {
            j+=1.0;
            harmonic+=1.0/pow(j,z);
      }

      // And fill in the domain
      const unsigned long long maxValue = ~static_cast<unsigned long long>(0);
      const double maxValueDouble = static_cast<double>(maxValue);
      double lastDomain=1.0*pow(1.0,z)/harmonic;
      domain[0]=approx(maxValueDouble*lastDomain);
      j=1.0;
      for (unsigned index=1;index<width;index++) {
            j+=1.0;
            lastDomain+=1.0/pow(j,z)/harmonic;
            domain[index]=approx(maxValueDouble*lastDomain);
      }
}
//---------------------------------------------------------------------------
unsigned RandomZipf::next()
/// The next value
{
      // Create a uniform value first
      unsigned long long value=(static_cast<unsigned long long>(source.next())<<32)|static_cast<unsigned long long>(source.next());

      // And lookup in the domain
      unsigned left=0,right=domain.size();
      while (left<right) {
            unsigned middle=(left+right)/2;
            if (value<domain[middle]) {
                  right=middle;
            } else if (value>domain[middle]) {
                  left=middle+1;
            } else return lower+middle;
      }
      if (left>=domain.size())
            return upper; else
            return lower+left;
}
//---------------------------------------------------------------------------
RandomDomain::RandomDomain()
: lower(0),upper(0)
// Constructor
{
}
//---------------------------------------------------------------------------
RandomDomain::RandomDomain(RandomSource& source,unsigned lower,unsigned upper)
// Constructor
{
      setRange(source,lower,upper);
}
//---------------------------------------------------------------------------
void RandomDomain::setRange(RandomSource& source,unsigned lower,unsigned upper)
// Change the range
{
      domain.resize(upper-lower+1);
      for (unsigned index=lower;index<=upper;index++)
            domain[index-lower]=index;

      shuffle(source,domain);

      this->lower=lower;
      this->upper=upper;
}
//---------------------------------------------------------------------------
#endif
